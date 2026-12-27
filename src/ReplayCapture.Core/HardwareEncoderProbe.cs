using System.Diagnostics;

namespace ReplayCapture.Core;

public sealed record EncoderCapability(string Encoder, bool Available, string Detail);

public sealed class HardwareEncoderProbe
{
    private static readonly string[] KnownNvencEncoders =
    [
        "h264_nvenc",
        "hevc_nvenc",
        "av1_nvenc"
    ];

    private readonly string _ffmpegPath;

    public HardwareEncoderProbe(string ffmpegPath = "ffmpeg")
    {
        _ffmpegPath = ffmpegPath;
    }

    public async Task<IReadOnlyList<EncoderCapability>> ProbeAsync(
        CancellationToken cancellationToken = default)
    {
        var capabilities = new List<EncoderCapability>(KnownNvencEncoders.Length);
        foreach (var encoder in KnownNvencEncoders)
        {
            var result = await SmokeTestAsync(encoder, cancellationToken).ConfigureAwait(false);
            capabilities.Add(new EncoderCapability(encoder, result.Available, result.Detail));
        }

        return capabilities;
    }

    private async Task<(bool Available, string Detail)> SmokeTestAsync(
        string encoder,
        CancellationToken cancellationToken)
    {
        var startInfo = new ProcessStartInfo
        {
            FileName = _ffmpegPath,
            UseShellExecute = false,
            RedirectStandardError = true,
            RedirectStandardOutput = true,
            CreateNoWindow = true
        };
        startInfo.ArgumentList.Add("-hide_banner");
        startInfo.ArgumentList.Add("-loglevel");
        startInfo.ArgumentList.Add("error");
        startInfo.ArgumentList.Add("-f");
        startInfo.ArgumentList.Add("lavfi");
        startInfo.ArgumentList.Add("-i");
        startInfo.ArgumentList.Add("color=size=640x480:rate=1");
        startInfo.ArgumentList.Add("-frames:v");
        startInfo.ArgumentList.Add("1");
        startInfo.ArgumentList.Add("-c:v");
        startInfo.ArgumentList.Add(encoder);
        startInfo.ArgumentList.Add("-f");
        startInfo.ArgumentList.Add("null");
        startInfo.ArgumentList.Add("-");

        using var process = new Process { StartInfo = startInfo };
        process.Start();
        var errorTask = process.StandardError.ReadToEndAsync(cancellationToken);
        var outputTask = process.StandardOutput.ReadToEndAsync(cancellationToken);
        await process.WaitForExitAsync(cancellationToken).ConfigureAwait(false);
        var error = (await errorTask.ConfigureAwait(false)).Trim();
        _ = await outputTask.ConfigureAwait(false);
        return process.ExitCode == 0
            ? (true, "Smoke test passed.")
            : (false, string.IsNullOrWhiteSpace(error) ? $"Exit code {process.ExitCode}." : error);
    }
}
