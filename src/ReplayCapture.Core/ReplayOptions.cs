namespace ReplayCapture.Core;

public sealed record ReplayOptions(
    TimeSpan BufferDuration,
    TimeSpan SegmentDuration,
    long MaxDiskBytes,
    string TempDirectory,
    string OutputDirectory)
{
    public static ReplayOptions CreateDefault(string rootDirectory)
    {
        return new ReplayOptions(
            TimeSpan.FromMinutes(2),
            TimeSpan.FromSeconds(2),
            2L * 1024 * 1024 * 1024,
            Path.Combine(rootDirectory, "segments"),
            Path.Combine(rootDirectory, "clips"));
    }

    public void Validate()
    {
        if (BufferDuration <= TimeSpan.Zero)
            throw new ArgumentOutOfRangeException(nameof(BufferDuration));
        if (SegmentDuration <= TimeSpan.Zero || SegmentDuration > BufferDuration)
            throw new ArgumentOutOfRangeException(nameof(SegmentDuration));
        if (MaxDiskBytes <= 0)
            throw new ArgumentOutOfRangeException(nameof(MaxDiskBytes));
        if (string.IsNullOrWhiteSpace(TempDirectory))
            throw new ArgumentException("A segment directory is required.", nameof(TempDirectory));
        if (string.IsNullOrWhiteSpace(OutputDirectory))
            throw new ArgumentException("An output directory is required.", nameof(OutputDirectory));
    }
}
