using System.Diagnostics;
using ReplayCapture.Core;

var root = Path.Combine(Path.GetTempPath(), $"ReplayCaptureTests-{Guid.NewGuid():N}");
Directory.CreateDirectory(root);

try
{
    var options = ReplayOptions.CreateDefault(root) with
    {
        BufferDuration = TimeSpan.FromSeconds(2),
        SegmentDuration = TimeSpan.FromSeconds(1),
        MaxDiskBytes = 1024 * 1024
    };

    var buffer = new SegmentRingBuffer(options);
    var start = DateTimeOffset.UtcNow - TimeSpan.FromSeconds(4);
    for (var index = 0; index < 4; index++)
    {
        await using var data = new MemoryStream(new byte[1024]);
        await buffer.AppendAsync(data, start, options.SegmentDuration);
        start += options.SegmentDuration;
    }

    var recent = await buffer.GetRecentAsync(TimeSpan.FromSeconds(2));
    Assert(recent.Count == 2, $"Expected 2 recent segments, got {recent.Count}.");
    Assert(recent.All(segment => File.Exists(segment.Path)), "A retained segment is missing.");

    await buffer.DisposeAsync();
    var reloadedBuffer = new SegmentRingBuffer(options);
    var reloaded = await reloadedBuffer.GetRecentAsync(TimeSpan.FromSeconds(2));
    Assert(reloaded.Count == 2, $"Expected 2 segments after reload, got {reloaded.Count}.");

    var manifestPath = await reloadedBuffer.ExportManifestAsync(TimeSpan.FromSeconds(2));
    Assert(File.Exists(manifestPath), "The manifest was not written.");
    await reloadedBuffer.DisposeAsync();

    var ffmpegPath = FindFfmpeg();
    if (ffmpegPath is not null)
    {
        var capabilities = await new HardwareEncoderProbe(ffmpegPath).ProbeAsync();
        Assert(capabilities.Count == 3, "The NVENC capability list is incomplete.");
        Assert(capabilities.All(capability => !string.IsNullOrWhiteSpace(capability.Detail)), "A capability has no diagnostic detail.");

        var mediaRoot = Path.Combine(root, "media");
        Directory.CreateDirectory(mediaRoot);
        var firstSegment = Path.Combine(mediaRoot, "one.mkv");
        var secondSegment = Path.Combine(mediaRoot, "two.mkv");
        RunProcess(ffmpegPath, $"-hide_banner -loglevel error -f lavfi -i testsrc=size=160x120:rate=15 -t 1 -c:v libx264 -pix_fmt yuv420p -an -f matroska -y \"{firstSegment}\"");
        RunProcess(ffmpegPath, $"-hide_banner -loglevel error -f lavfi -i color=c=red:size=160x120:rate=15 -t 1 -c:v libx264 -pix_fmt yuv420p -an -f matroska -y \"{secondSegment}\"");

        var assembledPath = Path.Combine(mediaRoot, "joined.mp4");
        var assembler = new FfmpegReplayAssembler(ffmpegPath);
        var segments = new[]
        {
            new ReplaySegment(firstSegment, DateTimeOffset.UtcNow, TimeSpan.FromSeconds(1), new FileInfo(firstSegment).Length),
            new ReplaySegment(secondSegment, DateTimeOffset.UtcNow.AddSeconds(1), TimeSpan.FromSeconds(1), new FileInfo(secondSegment).Length)
        };
        await assembler.AssembleAsync(segments, assembledPath);
        Assert(new FileInfo(assembledPath).Length > 0, "The assembled media file is empty.");
    }

    Console.WriteLine("ReplayCapture.Core tests passed.");
}
finally
{
    if (Directory.Exists(root))
        Directory.Delete(root, recursive: true);
}

static void Assert(bool condition, string message)
{
    if (!condition)
        throw new InvalidOperationException(message);
}

static string? FindFfmpeg()
{
    var fromEnvironment = Environment.GetEnvironmentVariable("FFMPEG_PATH");
    if (!string.IsNullOrWhiteSpace(fromEnvironment) && File.Exists(fromEnvironment))
        return fromEnvironment;

    var executable = OperatingSystem.IsWindows() ? "ffmpeg.exe" : "ffmpeg";
    return (Environment.GetEnvironmentVariable("PATH") ?? string.Empty)
        .Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries)
        .Select(directory => Path.Combine(directory.Trim('"'), executable))
        .FirstOrDefault(File.Exists);
}

static void RunProcess(string executable, string arguments)
{
    using var process = Process.Start(new ProcessStartInfo
    {
        FileName = executable,
        Arguments = arguments,
        UseShellExecute = false,
        RedirectStandardError = true,
        CreateNoWindow = true
    });
    if (process is null)
        throw new InvalidOperationException("Unable to start FFmpeg.");

    var error = process.StandardError.ReadToEnd();
    process.WaitForExit();
    if (process.ExitCode != 0)
        throw new InvalidOperationException($"FFmpeg test command failed: {error.Trim()}");
}
