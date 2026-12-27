using System.Diagnostics;
using System.Text;

namespace ReplayCapture.Core;

public sealed class FfmpegReplayAssembler
{
    private readonly string _ffmpegPath;

    public FfmpegReplayAssembler(string ffmpegPath = "ffmpeg")
    {
        _ffmpegPath = ffmpegPath;
    }

    public async Task<string> AssembleAsync(
        IReadOnlyList<ReplaySegment> segments,
        string outputPath,
        CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(segments);
        if (segments.Count == 0)
            throw new ArgumentException("At least one segment is required.", nameof(segments));
        if (string.IsNullOrWhiteSpace(outputPath))
            throw new ArgumentException("An output path is required.", nameof(outputPath));

        foreach (var segment in segments)
        {
            if (!File.Exists(segment.Path))
                throw new FileNotFoundException("A replay segment is missing.", segment.Path);
        }

        var outputDirectory = Path.GetDirectoryName(Path.GetFullPath(outputPath));
        Directory.CreateDirectory(outputDirectory!);
        var partialOutput = Path.Combine(
            outputDirectory!,
            $".{Path.GetFileNameWithoutExtension(outputPath)}-{Guid.NewGuid():N}.partial{Path.GetExtension(outputPath)}");
        var listPath = Path.Combine(Path.GetTempPath(), $"replay-concat-{Guid.NewGuid():N}.txt");

        try
        {
            await File.WriteAllLinesAsync(
                listPath,
                segments.OrderBy(segment => segment.StartedAt).Select(segment => $"file '{EscapeConcatPath(segment.Path)}'"),
                new UTF8Encoding(encoderShouldEmitUTF8Identifier: false),
                cancellationToken).ConfigureAwait(false);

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
            startInfo.ArgumentList.Add("concat");
            startInfo.ArgumentList.Add("-safe");
            startInfo.ArgumentList.Add("0");
            startInfo.ArgumentList.Add("-i");
            startInfo.ArgumentList.Add(listPath);
            startInfo.ArgumentList.Add("-map");
            startInfo.ArgumentList.Add("0");
            startInfo.ArgumentList.Add("-c");
            startInfo.ArgumentList.Add("copy");
            startInfo.ArgumentList.Add("-movflags");
            startInfo.ArgumentList.Add("+faststart");
            startInfo.ArgumentList.Add("-y");
            startInfo.ArgumentList.Add(partialOutput);

            using var process = new Process { StartInfo = startInfo };
            process.Start();
            var errorTask = process.StandardError.ReadToEndAsync(cancellationToken);
            var outputTask = process.StandardOutput.ReadToEndAsync(cancellationToken);
            await process.WaitForExitAsync(cancellationToken).ConfigureAwait(false);
            var error = await errorTask.ConfigureAwait(false);
            _ = await outputTask.ConfigureAwait(false);

            if (process.ExitCode != 0)
                throw new InvalidOperationException($"FFmpeg failed with exit code {process.ExitCode}: {error.Trim()}");

            File.Move(partialOutput, outputPath, overwrite: true);
            return outputPath;
        }
        finally
        {
            TryDelete(listPath);
            TryDelete(partialOutput);
        }
    }

    private static string EscapeConcatPath(string path)
    {
        return Path.GetFullPath(path).Replace("'", "'\\''", StringComparison.Ordinal);
    }

    private static void TryDelete(string path)
    {
        try
        {
            File.Delete(path);
        }
        catch (IOException)
        {
        }
        catch (UnauthorizedAccessException)
        {
        }
    }
}
