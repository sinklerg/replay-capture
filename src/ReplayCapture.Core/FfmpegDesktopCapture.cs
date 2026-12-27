using System.Diagnostics;

namespace ReplayCapture.Core;

public sealed record FfmpegDesktopCaptureOptions(
    string FfmpegPath,
    string SegmentDirectory,
    TimeSpan SegmentDuration,
    int FrameRate,
    string Encoder,
    string Preset)
{
    public void Validate()
    {
        if (string.IsNullOrWhiteSpace(FfmpegPath))
            throw new ArgumentException("FFmpeg path is required.", nameof(FfmpegPath));
        if (string.IsNullOrWhiteSpace(SegmentDirectory))
            throw new ArgumentException("A segment directory is required.", nameof(SegmentDirectory));
        if (SegmentDuration <= TimeSpan.Zero)
            throw new ArgumentOutOfRangeException(nameof(SegmentDuration));
        if (FrameRate is < 1 or > 240)
            throw new ArgumentOutOfRangeException(nameof(FrameRate));
        if (string.IsNullOrWhiteSpace(Encoder))
            throw new ArgumentException("An encoder is required.", nameof(Encoder));
        if (string.IsNullOrWhiteSpace(Preset))
            throw new ArgumentException("An encoder preset is required.", nameof(Preset));
    }
}

public sealed class FfmpegDesktopCapture
{
    private readonly FfmpegDesktopCaptureOptions _options;

    public FfmpegDesktopCapture(FfmpegDesktopCaptureOptions options)
    {
        options.Validate();
        _options = options;
    }

    public async Task RunAsync(
        SegmentRingBuffer buffer,
        CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(buffer);
        Directory.CreateDirectory(_options.SegmentDirectory);
        var sessionStart = DateTimeOffset.UtcNow;
        var process = StartProcess();
        var processed = new HashSet<int>();
        var knownSizes = new Dictionary<string, long>(StringComparer.OrdinalIgnoreCase);
        var errorTask = process.StandardError.ReadToEndAsync(CancellationToken.None);

        try
        {
            while (!process.HasExited)
            {
                await IngestAsync(buffer, sessionStart, processed, knownSizes, drain: false, cancellationToken)
                    .ConfigureAwait(false);
                await Task.Delay(250, cancellationToken).ConfigureAwait(false);
            }

            await process.WaitForExitAsync(cancellationToken).ConfigureAwait(false);
            await IngestAsync(buffer, sessionStart, processed, knownSizes, drain: true, cancellationToken)
                .ConfigureAwait(false);
            var error = (await errorTask.ConfigureAwait(false)).Trim();
            if (process.ExitCode != 0 && !cancellationToken.IsCancellationRequested)
                throw new InvalidOperationException($"FFmpeg capture failed with exit code {process.ExitCode}: {error}");
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            await StopProcessAsync(process).ConfigureAwait(false);
            await IngestAsync(buffer, sessionStart, processed, knownSizes, drain: true, CancellationToken.None)
                .ConfigureAwait(false);
        }
        finally
        {
            if (!process.HasExited)
                process.Kill(entireProcessTree: true);
            process.Dispose();
        }
    }

    private Process StartProcess()
    {
        var startInfo = new ProcessStartInfo
        {
            FileName = _options.FfmpegPath,
            UseShellExecute = false,
            RedirectStandardError = true,
            RedirectStandardInput = true,
            CreateNoWindow = true
        };
        startInfo.ArgumentList.Add("-hide_banner");
        startInfo.ArgumentList.Add("-loglevel");
        startInfo.ArgumentList.Add("error");
        startInfo.ArgumentList.Add("-f");
        startInfo.ArgumentList.Add("gdigrab");
        startInfo.ArgumentList.Add("-framerate");
        startInfo.ArgumentList.Add(_options.FrameRate.ToString());
        startInfo.ArgumentList.Add("-draw_mouse");
        startInfo.ArgumentList.Add("1");
        startInfo.ArgumentList.Add("-i");
        startInfo.ArgumentList.Add("desktop");
        startInfo.ArgumentList.Add("-c:v");
        startInfo.ArgumentList.Add(_options.Encoder);
        startInfo.ArgumentList.Add("-preset");
        startInfo.ArgumentList.Add(_options.Preset);
        startInfo.ArgumentList.Add("-pix_fmt");
        startInfo.ArgumentList.Add("yuv420p");
        startInfo.ArgumentList.Add("-g");
        startInfo.ArgumentList.Add((_options.FrameRate * Math.Max(1, (int)_options.SegmentDuration.TotalSeconds)).ToString());
        startInfo.ArgumentList.Add("-f");
        startInfo.ArgumentList.Add("segment");
        startInfo.ArgumentList.Add("-segment_time");
        startInfo.ArgumentList.Add(_options.SegmentDuration.TotalSeconds.ToString(System.Globalization.CultureInfo.InvariantCulture));
        startInfo.ArgumentList.Add("-reset_timestamps");
        startInfo.ArgumentList.Add("1");
        startInfo.ArgumentList.Add("-segment_format");
        startInfo.ArgumentList.Add("matroska");
        startInfo.ArgumentList.Add("-y");
        startInfo.ArgumentList.Add(Path.Combine(_options.SegmentDirectory, "capture-%06d.mkv"));

        var process = new Process { StartInfo = startInfo };
        process.Start();
        return process;
    }

    private async Task IngestAsync(
        SegmentRingBuffer buffer,
        DateTimeOffset sessionStart,
        HashSet<int> processed,
        Dictionary<string, long> knownSizes,
        bool drain,
        CancellationToken cancellationToken)
    {
        foreach (var file in Directory.EnumerateFiles(_options.SegmentDirectory, "capture-*.mkv")
                     .OrderBy(path => path, StringComparer.OrdinalIgnoreCase))
        {
            if (!TryGetIndex(file, out var index) || processed.Contains(index))
                continue;

            var info = new FileInfo(file);
            if (!drain &&
                (!knownSizes.TryGetValue(file, out var previousSize) || previousSize != info.Length ||
                 DateTime.UtcNow - info.LastWriteTimeUtc < TimeSpan.FromMilliseconds(500)))
            {
                knownSizes[file] = info.Length;
                continue;
            }

            try
            {
                await buffer.AdoptAsync(
                    file,
                    sessionStart + TimeSpan.FromTicks(_options.SegmentDuration.Ticks * index),
                    _options.SegmentDuration,
                    cancellationToken).ConfigureAwait(false);
                processed.Add(index);
            }
            catch (IOException)
            {
                knownSizes[file] = info.Length;
            }
        }
    }

    private static bool TryGetIndex(string path, out int index)
    {
        var name = Path.GetFileNameWithoutExtension(path);
        return int.TryParse(name["capture-".Length..], out index);
    }

    private static async Task StopProcessAsync(Process process)
    {
        if (process.HasExited)
            return;

        try
        {
            await process.StandardInput.WriteLineAsync("q").ConfigureAwait(false);
            await process.StandardInput.FlushAsync().ConfigureAwait(false);
            using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(3));
            await process.WaitForExitAsync(timeout.Token).ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            if (!process.HasExited)
                process.Kill(entireProcessTree: true);
        }
        catch (InvalidOperationException)
        {
        }
    }
}
