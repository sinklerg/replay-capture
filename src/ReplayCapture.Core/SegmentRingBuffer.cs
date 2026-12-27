using System.Globalization;

namespace ReplayCapture.Core;

public sealed class SegmentRingBuffer : IAsyncDisposable
{
    private const string SegmentPrefix = "segment-";
    private const string SegmentExtension = ".mkv";

    private readonly ReplayOptions _options;
    private readonly SemaphoreSlim _gate = new(1, 1);
    private readonly List<ReplaySegment> _segments;

    public SegmentRingBuffer(ReplayOptions options)
    {
        options.Validate();
        _options = options;
        Directory.CreateDirectory(options.TempDirectory);
        Directory.CreateDirectory(options.OutputDirectory);
        _segments = LoadExistingSegments();
    }

    public async Task<ReplaySegment> AppendAsync(
        Stream encodedSegment,
        DateTimeOffset startedAt,
        TimeSpan duration,
        CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(encodedSegment);
        if (duration <= TimeSpan.Zero)
            throw new ArgumentOutOfRangeException(nameof(duration));

        await _gate.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            var id = $"{startedAt.UtcTicks}-{duration.Ticks}-{Guid.NewGuid():N}";
            var partialPath = Path.Combine(_options.TempDirectory, $"{SegmentPrefix}{id}.partial");
            var segmentPath = Path.Combine(_options.TempDirectory, $"{SegmentPrefix}{id}{SegmentExtension}");

            try
            {
                await using (var output = new FileStream(
                    partialPath,
                    FileMode.CreateNew,
                    FileAccess.Write,
                    FileShare.None,
                    1024 * 1024,
                    FileOptions.Asynchronous | FileOptions.SequentialScan))
                {
                    await encodedSegment.CopyToAsync(output, cancellationToken).ConfigureAwait(false);
                    await output.FlushAsync(cancellationToken).ConfigureAwait(false);
                    output.Flush(flushToDisk: true);
                }

                File.Move(partialPath, segmentPath);
            }
            catch
            {
                TryDelete(partialPath);
                TryDelete(segmentPath);
                throw;
            }

            var segment = new ReplaySegment(
                segmentPath,
                startedAt,
                duration,
                new FileInfo(segmentPath).Length);
            _segments.Add(segment);
            _segments.Sort(static (left, right) => left.StartedAt.CompareTo(right.StartedAt));
            TrimExpiredSegments(startedAt + duration);
            return segment;
        }
        finally
        {
            _gate.Release();
        }
    }

    public async Task<ReplaySegment> AdoptAsync(
        string sourcePath,
        DateTimeOffset startedAt,
        TimeSpan duration,
        CancellationToken cancellationToken = default)
    {
        if (string.IsNullOrWhiteSpace(sourcePath))
            throw new ArgumentException("A source path is required.", nameof(sourcePath));
        if (duration <= TimeSpan.Zero)
            throw new ArgumentOutOfRangeException(nameof(duration));

        await _gate.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            if (!File.Exists(sourcePath))
                throw new FileNotFoundException("The segment to adopt is missing.", sourcePath);

            var id = $"{startedAt.UtcTicks}-{duration.Ticks}-{Guid.NewGuid():N}";
            var targetPath = Path.Combine(_options.TempDirectory, $"{SegmentPrefix}{id}{SegmentExtension}");
            File.Move(sourcePath, targetPath);

            var segment = new ReplaySegment(
                targetPath,
                startedAt,
                duration,
                new FileInfo(targetPath).Length);
            _segments.Add(segment);
            _segments.Sort(static (left, right) => left.StartedAt.CompareTo(right.StartedAt));
            TrimExpiredSegments(startedAt + duration);
            return segment;
        }
        finally
        {
            _gate.Release();
        }
    }

    public async Task<IReadOnlyList<ReplaySegment>> GetRecentAsync(
        TimeSpan duration,
        CancellationToken cancellationToken = default)
    {
        if (duration <= TimeSpan.Zero)
            throw new ArgumentOutOfRangeException(nameof(duration));

        await _gate.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            var end = _segments.Count == 0 ? DateTimeOffset.UtcNow : _segments[^1].EndedAt;
            var cutoff = end - duration;
            return _segments
                .Where(segment => segment.EndedAt > cutoff)
                .OrderBy(segment => segment.StartedAt)
                .ToArray();
        }
        finally
        {
            _gate.Release();
        }
    }

    public async Task<string> ExportManifestAsync(
        TimeSpan duration,
        string? outputPath = null,
        CancellationToken cancellationToken = default)
    {
        var segments = await GetRecentAsync(duration, cancellationToken).ConfigureAwait(false);
        var path = outputPath ?? Path.Combine(
            _options.OutputDirectory,
            $"replay-{DateTimeOffset.UtcNow:yyyyMMdd-HHmmss}.json");

        var manifest = new ReplayManifest(path, DateTimeOffset.UtcNow, segments);
        await using var output = new FileStream(
            path,
            FileMode.Create,
            FileAccess.Write,
            FileShare.None,
            16 * 1024,
            FileOptions.Asynchronous | FileOptions.SequentialScan);
        await JsonSerializer.SerializeAsync(output, manifest, cancellationToken: cancellationToken)
            .ConfigureAwait(false);
        await output.FlushAsync(cancellationToken).ConfigureAwait(false);
        return path;
    }

    private List<ReplaySegment> LoadExistingSegments()
    {
        var loaded = new List<ReplaySegment>();
        foreach (var file in Directory.EnumerateFiles(_options.TempDirectory, $"*{SegmentExtension}"))
        {
            if (!TryParseSegment(file, out var segment))
            {
                TryDelete(file);
                continue;
            }

            loaded.Add(segment);
        }

        loaded.Sort(static (left, right) => left.StartedAt.CompareTo(right.StartedAt));
        var now = loaded.Count == 0 ? DateTimeOffset.UtcNow : loaded[^1].EndedAt;
        TrimExpiredSegments(loaded, now);
        return loaded;
    }

    private void TrimExpiredSegments(DateTimeOffset currentEnd)
    {
        TrimExpiredSegments(_segments, currentEnd);
    }

    private void TrimExpiredSegments(List<ReplaySegment> segments, DateTimeOffset currentEnd)
    {
        var cutoff = currentEnd - _options.BufferDuration;
        var totalBytes = segments.Sum(segment => segment.Bytes);
        var index = 0;
        while (index < segments.Count &&
               (segments[index].EndedAt <= cutoff || totalBytes > _options.MaxDiskBytes))
        {
            var segment = segments[index++];
            totalBytes -= segment.Bytes;
            TryDelete(segment.Path);
        }

        if (index > 0)
            segments.RemoveRange(0, index);
    }

    private static bool TryParseSegment(string path, out ReplaySegment segment)
    {
        segment = null!;
        var name = Path.GetFileNameWithoutExtension(path);
        if (!name.StartsWith(SegmentPrefix, StringComparison.Ordinal))
            return false;

        var parts = name[SegmentPrefix.Length..].Split('-');
        if (parts.Length < 2 ||
            !long.TryParse(parts[0], NumberStyles.Integer, CultureInfo.InvariantCulture, out var startedTicks) ||
            !long.TryParse(parts[1], NumberStyles.Integer, CultureInfo.InvariantCulture, out var durationTicks))
            return false;

        var info = new FileInfo(path);
        segment = new ReplaySegment(
            path,
            new DateTimeOffset(startedTicks, TimeSpan.Zero),
            TimeSpan.FromTicks(durationTicks),
            info.Length);
        return true;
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

    public ValueTask DisposeAsync()
    {
        _gate.Dispose();
        return ValueTask.CompletedTask;
    }
}

public sealed record ReplayManifest(
    string ManifestPath,
    DateTimeOffset ExportedAt,
    IReadOnlyList<ReplaySegment> Segments);
