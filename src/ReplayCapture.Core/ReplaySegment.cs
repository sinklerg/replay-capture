namespace ReplayCapture.Core;

public sealed record ReplaySegment(
    string Path,
    DateTimeOffset StartedAt,
    TimeSpan Duration,
    long Bytes)
{
    public DateTimeOffset EndedAt => StartedAt + Duration;
}
