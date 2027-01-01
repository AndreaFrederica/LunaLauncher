namespace Luna.Download;

/// <summary>
/// Represents a single downloadable file with state tracking.
/// </summary>
public class DownloadFile
{
    internal volatile global::Downloader.Chunk[]? Segments;
    internal volatile Func<(long Start, long Length, long Position)[]>? RangeSnapshot;
    internal bool SkipProbe, SingleSmall, Diagnostics;
    internal bool SlowTakeover = true;
    internal string? ResumePath;
    internal int SlowKiB = 16;
    internal int TimeoutMs = 60000;
    internal int ReadTimeoutMs => SlowTakeover && (TimeoutMs < 0 || TimeoutMs > 15000) ? 15000 : TimeoutMs;
    internal string Language = "";
    internal long DnsStart, ConnectStart;
    internal long DnsMs = -1, ConnectMs = -1, FirstByteMs = -1, BodyMs = -1;
    internal int HttpMajor;
    public int Id { get; } = LoaderBase.GetUuid();
    public string LocalPath { get; set; }
    public string LocalName { get; }
    public List<string> Urls { get; }
    // Owned by this task; never mutate the shared connection pool's headers.
    internal Dictionary<string, Dictionary<string, string>> SourceHeaders { get; } = new(StringComparer.Ordinal);
    internal System.Collections.Concurrent.ConcurrentDictionary<string, int> SourceStatus { get; } = new(StringComparer.Ordinal);
    public FileChecker? Check { get; }
    public bool UseBrowserUserAgent { get; }
    public string CustomUserAgent { get; }
    public NetState State { get; set; } = NetState.WaitingToCheck;
    public long TotalSize { get; set; } = -1;
    public bool IsUnknownSize { get; set; } = true;
    public long DownloadedBytes { get; set; }
    public bool IsCopy { get; set; }
    public long Speed { get; set; }
    public int ActiveThreads { get; set; }

    private readonly object _sync = new();
    private readonly List<Exception> _errors = new();
    private readonly List<LoaderDownload> _loaders = new();

    public IReadOnlyList<Exception> Errors
    {
        get { lock (_sync) return _errors.ToArray(); }
    }

    public IReadOnlyList<LoaderDownload> Loaders
    {
        get { lock (_sync) return _loaders.ToArray(); }
    }

    public void AddError(Exception error)
    {
        lock (_sync) _errors.Add(error);
    }

    public void AddErrors(IEnumerable<Exception> errors)
    {
        lock (_sync) _errors.AddRange(errors);
    }

    public bool RegisterLoader(LoaderDownload loader)
    {
        lock (_sync)
        {
            if (_loaders.Contains(loader)) return false;
            _loaders.Add(loader);
            return true;
        }
    }

    public double Progress
    {
        get
        {
            return State switch
            {
                NetState.WaitingToCheck => 0,
                NetState.WaitingToDownload => 0.01,
                NetState.Connecting => 0.02,
                NetState.Reading => 0.04,
                NetState.Downloading when TotalSize > 0 => Math.Clamp((double)DownloadedBytes / TotalSize, 0.05, 1),
                NetState.Downloading => 0.5,
                NetState.Merging => 0.99,
                NetState.Finished or NetState.Interrupted => 1,
                _ => 0
            };
        }
    }

    /// <summary>
    /// Raised for sustained downloads only. Short transfers skip intermediate
    /// progress events and report their terminal state directly.
    /// Used by the native export layer to push events to the host process.
    /// </summary>
    public event Action<DownloadFile>? ProgressChanged;

    // Restored ranges and cache hits must not inflate network throughput.
    private long _transferred;
    internal long Transferred => Interlocked.Read(ref _transferred);
    internal void RecordBytes(long count) => Interlocked.Add(ref _transferred, count);

    internal Timer BeginProgressNotifications()
    {
        Speed = 0;
        var samples = new Queue<(long Time, long Bytes)>();
        samples.Enqueue((Environment.TickCount64, Interlocked.Read(ref _transferred)));
        return new Timer(_ =>
        {
            lock (samples)
            {
                var now = Environment.TickCount64;
                var bytes = Interlocked.Read(ref _transferred);
                while (samples.Count > 1 && (samples.Count > 4 || now - samples.Peek().Time > 1150)) samples.Dequeue();
                var first = samples.Peek();
                samples.Enqueue((now, bytes));
                Speed = (bytes - first.Bytes) * 1000 / Math.Max(1, now - first.Time);
                if (State != NetState.Downloading) return;
                try { ProgressChanged?.Invoke(this); } catch { /* host callbacks must not interrupt downloads */ }
            }
        }, null, 250, 250);
    }

    public DownloadFile(IEnumerable<string> urls, string localPath, FileChecker? checker = null,
        bool useBrowserUserAgent = false, string customUserAgent = "")
    {
        Urls = urls.Where(url => !string.IsNullOrWhiteSpace(url)).Distinct().ToList();
        LocalPath = localPath;
        LocalName = Path.GetFileName(localPath);
        Check = checker;
        if (checker?.ActualSize is >= 0)
        {
            TotalSize = checker.ActualSize;
            IsUnknownSize = false;
        }
        UseBrowserUserAgent = useBrowserUserAgent;
        CustomUserAgent = customUserAgent;
    }
}
