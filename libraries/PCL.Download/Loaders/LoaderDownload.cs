using System.Collections.Concurrent;

namespace PCL.Download;

/// <summary>
/// Batch download orchestrator with parallel file downloads, retry, and progress aggregation.
/// </summary>
public class LoaderDownload : LoaderBase
{
    public SafeList<DownloadFile> Files;
    private bool _abortRequested;
    private CancellationTokenSource? _cts;
    public int FailCount { get; set; }

    public override double Progress
    {
        get => State >= LoadState.Finished ? 1 : (Files.Any() ? Files.Average(f => f.Progress) : 0);
        set => throw new InvalidOperationException("文件下载不允许指定进度");
    }

    public LoaderDownload(string name, List<DownloadFile> fileTasks) : base(name)
    {
        Files = new SafeList<DownloadFile>(fileTasks ?? new List<DownloadFile>());
    }

    public override void Start(object? input = null, bool isForceRestart = false)
    {
        lock (LockState)
        {
            if (State == LoadState.Loading) return;
            if (input is List<DownloadFile> inputFiles)
                Files = new SafeList<DownloadFile>(inputFiles);
            Error = null;
            _abortRequested = false;
            var source = _cts = new CancellationTokenSource();
            State = LoadState.Loading;
            NetManager.Instance.Start(this);
            _ = Task.Run(() => RunAsync(source));
        }
    }

    private async Task RunAsync(CancellationTokenSource source)
    {
        var cancellationToken = source.Token;
        var exceptions = new ConcurrentQueue<Exception>();
        try
        {
            using var semaphore = new SemaphoreSlim(GetMaxParallelFiles());
            // Submit small files first in smart mode, so large waiting files do
            // not occupy every local queue slot ahead of the asset downloads.
            var ordered = DownloadConfig.SmartConcurrency
                ? Files.OrderBy(f => f.Check?.ActualSize is >= 0 and <= DownloadConfig.SmallFileSize ? 0 : 1)
                : Files.AsEnumerable();
            var tasks = ordered.Select(async file =>
            {
                var entered = false;
                try
                {
                    await semaphore.WaitAsync(cancellationToken).ConfigureAwait(false);
                    entered = true;
                    await ProcessFileAsync(file, cancellationToken).ConfigureAwait(false);
                }
                catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested) { }
                catch (Exception ex)
                {
                    file.AddError(ex);
                    file.State = NetState.Interrupted;
                    exceptions.Enqueue(ex);
                    source.Cancel();
                }
                finally
                {
                    if (entered) semaphore.Release();
                }
            }).ToList();

            await Task.WhenAll(tasks).ConfigureAwait(false);
        }
        catch (Exception ex)
        {
            exceptions.Enqueue(ex);
        }
        Complete(exceptions.ToList());
    }

    private int GetMaxParallelFiles()
    {
        // The global scheduler owns the live limit, including changes during a batch.
        return Math.Max(1, Math.Min(Files.Count, 64));
    }

    private async Task ProcessFileAsync(DownloadFile file, CancellationToken cancellationToken)
    {
        cancellationToken.ThrowIfCancellationRequested();
        file.RegisterLoader(this);

        if (State >= LoadState.Finished) return;

        Directory.CreateDirectory(Path.GetDirectoryName(file.LocalPath)
            ?? throw new IOException("下载路径无效"));

        // Skip if existing file passes integrity check
        if (file.Check?.CanUseExistsFile == true && file.Check.Check(file.LocalPath) is null)
        {
            file.IsCopy = true;
            file.State = NetState.Finished;
            try { file.TotalSize = new FileInfo(file.LocalPath).Length; }
            catch (IOException) { file.TotalSize = -1; }
            file.DownloadedBytes = file.TotalSize;
            file.Speed = 0;
            file.ActiveThreads = 0;
            return;
        }

        using var fileSlot = await NetManager.Instance.AcquireFileSlotAsync(file.Check?.ActualSize ?? -1, cancellationToken).ConfigureAwait(false);
        file.State = NetState.Connecting;
        // File slots and range connections are independent controls. Known small
        // files use one connection; Downloader also checks the actual size and
        // server Range support before splitting unknown or larger files.
        var expectedSize = file.Check?.ActualSize ?? -1;
        var enableParallelChunks = expectedSize < 0 || expectedSize > DownloadConfig.SmallFileSize;

        for (var retry = 0; retry < 4; retry++)
        {
            cancellationToken.ThrowIfCancellationRequested();
            try
            {
                await FileDownloader.DownloadAsync(file.Urls, file.LocalPath,
                    file.UseBrowserUserAgent, file.CustomUserAgent,
                    cancellationToken, enableParallelChunks, file).ConfigureAwait(false);
                break;
            }
            catch (OperationCanceledException) { throw; }
            catch (Exception ex) when (retry < 3)
            {
                LogHelper.Log(ex, $"[Download] 重试 {retry + 1}/3：{file.LocalPath}");
                await Task.Delay(Random.Shared.Next(300, 500 + retry * 300), cancellationToken).ConfigureAwait(false);
            }
        }

        try { file.TotalSize = new FileInfo(file.LocalPath).Length; }
        catch (IOException) { file.TotalSize = -1; }
        file.IsUnknownSize = file.TotalSize < 0;
        file.DownloadedBytes = Math.Max(0, file.TotalSize);
        file.Speed = 0;
        file.ActiveThreads = 0;
        file.State = NetState.Finished;
    }

    // StateChanged allows the caller to retry against the same paths immediately.
    private void Complete(List<Exception> errors)
    {
        lock (LockState)
        {
            _cts?.Dispose();
            _cts = null;
            Error = errors.FirstOrDefault();
            FailCount += errors.Count;
            foreach (var file in Files)
            {
                // Failed files are already Interrupted when the worker exits.
                file.Speed = 0;
                file.ActiveThreads = 0;
                if (file.State >= NetState.Finished) continue;
                file.State = NetState.Interrupted;
                if (errors.Count > 0) file.AddErrors(errors);
            }
            NetManager.Instance.Finish(this);
            if (!_abortRequested && Error is null) RaisePreviewFinish();
            State = _abortRequested ? LoadState.Aborted : Error is null ? LoadState.Finished : LoadState.Failed;
        }
    }

    public override void Abort()
    {
        lock (LockState)
        {
            if (State != LoadState.Loading || _abortRequested) return;
            _abortRequested = true;
            _cts?.Cancel();
        }
    }
}
