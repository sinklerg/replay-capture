using ReplayCapture.Core;

if (args.Length > 0 && args[0].Equals("probe", StringComparison.OrdinalIgnoreCase))
{
    var ffmpegPath = args.Length > 1 ? args[1] : "ffmpeg";
    var probe = new HardwareEncoderProbe(ffmpegPath);
    foreach (var capability in await probe.ProbeAsync())
        Console.WriteLine($"{capability.Encoder}: {(capability.Available ? "available" : "unavailable")} ({capability.Detail})");
    return;
}

if (args.Length > 0 && args[0].Equals("capture", StringComparison.OrdinalIgnoreCase))
{
    if (args.Length < 2)
        throw new ArgumentException("Usage: capture <ffmpeg-path> [seconds]");

    var seconds = args.Length > 2 && int.TryParse(args[2], out var parsedSeconds) ? parsedSeconds : 8;
    var captureRoot = Path.Combine(Path.GetTempPath(), $"ReplayCaptureCapture-{Guid.NewGuid():N}");
    var captureOptions = ReplayOptions.CreateDefault(captureRoot) with
    {
        BufferDuration = TimeSpan.FromSeconds(20),
        SegmentDuration = TimeSpan.FromSeconds(2),
        MaxDiskBytes = 512L * 1024 * 1024
    };
    await using var captureBuffer = new SegmentRingBuffer(captureOptions);
    var capture = new FfmpegDesktopCapture(new FfmpegDesktopCaptureOptions(
        args[1],
        Path.Combine(captureRoot, "source"),
        captureOptions.SegmentDuration,
        30,
        "h264_nvenc",
        "p5"));
    using var captureTimeout = new CancellationTokenSource(TimeSpan.FromSeconds(Math.Max(1, seconds)));
    await capture.RunAsync(captureBuffer, captureTimeout.Token);
    var capturedSegments = await captureBuffer.GetRecentAsync(captureOptions.BufferDuration);
    if (capturedSegments.Count == 0)
        throw new InvalidOperationException("The capture produced no completed segments.");

    var clipPath = Path.Combine(captureOptions.OutputDirectory, "desktop-capture.mp4");
    await new FfmpegReplayAssembler(args[1]).AssembleAsync(capturedSegments, clipPath);
    Console.WriteLine($"Segments captured: {capturedSegments.Count}");
    Console.WriteLine($"Clip: {clipPath}");
    return;
}

var root = Path.Combine(Path.GetTempPath(), "ReplayCaptureDemo");
var options = ReplayOptions.CreateDefault(root) with
{
    BufferDuration = TimeSpan.FromSeconds(3),
    SegmentDuration = TimeSpan.FromMilliseconds(250),
    MaxDiskBytes = 1024 * 1024
};

await using var buffer = new SegmentRingBuffer(options);
var start = DateTimeOffset.UtcNow - TimeSpan.FromSeconds(5);

for (var index = 0; index < 20; index++)
{
    await using var segmentData = new MemoryStream(new byte[16 * 1024]);
    await buffer.AppendAsync(segmentData, start, options.SegmentDuration);
    start += options.SegmentDuration;
}

var recent = await buffer.GetRecentAsync(TimeSpan.FromSeconds(2));
var manifestPath = await buffer.ExportManifestAsync(TimeSpan.FromSeconds(2));
Console.WriteLine($"Segments retained: {recent.Count}");
Console.WriteLine($"Manifest: {manifestPath}");
