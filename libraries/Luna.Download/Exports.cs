using System.Collections.Concurrent;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;

namespace Luna.Download;

/// <summary>
/// Native C API exports for the Luna.Download NativeAOT shared library.
/// All exported methods are synchronous, use only blittable parameter types,
/// and never let exceptions escape into native code.
/// </summary>
public static class Exports
{
    private sealed class TaskHandle
    {
        public required LoaderDownload Loader { get; init; }
        public TaskCompletionSource<int> Done { get; } = new(TaskCreationOptions.RunContinuationsAsynchronously);
        public object EventSync { get; } = new();
        public string? ErrorMessage;
        public bool TerminalEventSent;
    }

    private static readonly ConcurrentDictionary<int, TaskHandle> Tasks = new();
    private static int _initialized;

    // ---- 事件推送 ----
    // eventType: 0=progress, 1=finished, 2=failed, 3=aborted
    // 回调签名 (Cdecl): void (*)(int taskId, int eventType, long downloaded, long total, long speed, int threads)
    public const int EventProgress = 0;
    public const int EventFinished = 1;
    public const int EventFailed = 2;
    public const int EventAborted = 3;

    private static IntPtr _eventCallback;

    /// <summary>
    /// Register a global event callback (native function pointer, Cdecl).
    /// The callback is invoked from .NET threadpool threads — the host must
    /// marshal to its own UI thread. Pass IntPtr.Zero to unregister.
    /// </summary>
    [UnmanagedCallersOnly(EntryPoint = "luna_download_set_event_callback")]
    public static void SetEventCallback(IntPtr callback)
    {
        _eventCallback = callback;
    }

    private static unsafe void RaiseEvent(int taskId, int eventType, long downloaded, long total, long speed, int threads)
    {
        var callback = _eventCallback;
        if (callback == IntPtr.Zero)
            return;
        var fn = (delegate* unmanaged[Cdecl]<int, int, long, long, long, int, void>)callback;
        try { fn(taskId, eventType, downloaded, total, speed, threads); }
        catch { /* host callback must never break the download */ }
    }

    // ========== 初始化/销毁 ==========

    [UnmanagedCallersOnly(EntryPoint = "luna_download_init")]
    public static int Init()
    {
        try
        {
            if (Interlocked.Exchange(ref _initialized, 1) == 1)
                return 0;
            _ = NetManager.Instance;
            return 0;
        }
        catch
        {
            return -1;
        }
    }

    [UnmanagedCallersOnly(EntryPoint = "luna_download_shutdown")]
    public static void Shutdown()
    {
        try
        {
            HttpTransfer.Shutdown();
            _eventCallback = IntPtr.Zero;
            foreach (var pair in Tasks)
            {
                try { pair.Value.Loader.Abort(); } catch { /* best effort */ }
            }
            Tasks.Clear();
            Interlocked.Exchange(ref _initialized, 0);
        }
        catch { /* never throw across the ABI boundary */ }
    }


    /// <summary>Block until the task completes. Returns 0=success, 1=failed, 2=cancelled.</summary>
    [UnmanagedCallersOnly(EntryPoint = "luna_download_wait")]
    public static int DownloadWait(int taskId) => WaitForTask(taskId);

    [UnmanagedCallersOnly(EntryPoint = "luna_download_abort")]
    public static void DownloadAbort(int taskId) => AbortTask(taskId);

    [UnmanagedCallersOnly(EntryPoint = "luna_download_release")]
    public static void ReleaseTask(int taskId)
    {
        try
        {
            Tasks.TryRemove(taskId, out _);
        }
        catch { /* best effort */ }
    }

    // v2 accepts one or more files. Each source owns its headers, not the whole batch.
    // [{ "localPath":"...", "sources":[{"url":"https://...", "headers":{"Accept":"..."}}] }]
    [UnmanagedCallersOnly(EntryPoint = "luna_download_start_v2")]
    public static int StartV2(IntPtr filesJsonPtr)
    {
        try
        {
            using var document = JsonDocument.Parse(Marshal.PtrToStringUTF8(filesJsonPtr) ?? "");
            var files = new List<DownloadFile>();
            foreach (var entry in document.RootElement.EnumerateArray())
            {
                var path = entry.GetProperty("localPath").GetString();
                if (string.IsNullOrWhiteSpace(path)) return -1;
                var size = entry.TryGetProperty("expectedSize", out var sizeNode) ? sizeNode.GetInt64() : -1;
                var hash = entry.TryGetProperty("hash", out var hashNode) ? hashNode.GetString() : null;
                var urls = new List<string>();
                var headers = new Dictionary<string, Dictionary<string, string>>(StringComparer.Ordinal);
                foreach (var source in entry.GetProperty("sources").EnumerateArray())
                {
                    var url = source.GetProperty("url").GetString();
                    if (url is null || !Uri.TryCreate(url, UriKind.Absolute, out var uri) ||
                        uri.Scheme is not ("http" or "https") || urls.Contains(url)) return -1;
                    urls.Add(url);
                    var values = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
                    headers.Add(url, values);
                    if (!source.TryGetProperty("headers", out var fields)) continue;
                    foreach (var field in fields.EnumerateObject())
                    {
                        var value = field.Value.GetString();
                        if (value is null || value.Contains('\r') || value.Contains('\n') ||
                            field.Name.ToLowerInvariant() is "host" or "range" or "if-range" or "content-length" or
                                "transfer-encoding" or "connection" or "proxy-authorization") return -1;
                        values.Add(field.Name, value);
                    }
                }
                if (urls.Count == 0) return -1;
                var checker = !string.IsNullOrEmpty(hash) || size >= 0 ? new FileChecker(actualSize: size, hash: hash) : null;
                var file = new DownloadFile(urls, path, checker);
                if (entry.TryGetProperty("resumeId", out var resumeNode) && Guid.TryParseExact(resumeNode.GetString(), "N", out var resumeId))
                    file.ResumePath = Path.Combine(Path.GetDirectoryName(path)!, resumeId.ToString("N") + ".luna-part");
                foreach (var pair in headers) file.SourceHeaders.Add(pair.Key, pair.Value);
                file.SkipProbe = entry.TryGetProperty("skipProbe", out var skip) && skip.GetBoolean();
                file.SingleSmall = entry.TryGetProperty("singleSmall", out var single) && single.GetBoolean();
                file.SlowTakeover = !entry.TryGetProperty("slowTakeover", out var takeover) || takeover.GetBoolean();
                if (entry.TryGetProperty("slowKiB", out var threshold)) file.SlowKiB = Math.Clamp(threshold.GetInt32(), 1, 1024);
                file.Diagnostics = entry.TryGetProperty("diagnostics", out var diag) && diag.GetBoolean();
                if (entry.TryGetProperty("language", out var language)) file.Language = language.GetString() ?? "";
                if (entry.TryGetProperty("timeoutSeconds", out var seconds))
                    file.TimeoutMs = seconds.GetInt32() <= 0 ? Timeout.Infinite : Math.Min(seconds.GetInt32(), 2147483) * 1000;
                files.Add(file);
            }
            if (files.Count == 0) return -1;
            var loader = new LoaderDownload($"Download ({files.Count} files)", files);
            var id = Register(loader);
            try
            {
                loader.Start();
                return id;
            }
            catch
            {
                Tasks.TryRemove(id, out _);
                throw;
            }
        }
        catch (Exception)
        {
            // Do not include the JSON descriptor or its header values in diagnostics.
            return -1;
        }
    }


    /// <summary>0=running, 1=finished, 2=failed, 3=aborted, -1=unknown task.</summary>
    [UnmanagedCallersOnly(EntryPoint = "luna_download_get_state")]
    public static int GetState(int taskId) => GetTaskState(taskId);

    /// <summary>Aggregate progress, 0.0 ~ 1.0.</summary>
    [UnmanagedCallersOnly(EntryPoint = "luna_download_get_progress")]
    public static double GetProgress(int taskId) => GetTaskProgress(taskId);

    /// <summary>
    /// Detailed per-file progress as a JSON string.
    /// The caller must free the returned pointer with luna_free_string.
    /// </summary>
    [UnmanagedCallersOnly(EntryPoint = "luna_download_get_progress_detail")]
    public static IntPtr GetProgressDetail(int taskId) => GetTaskProgressDetail(taskId);

    // ========== 全局状态 ==========

    /// <summary>Global download speed in bytes/sec across all active downloads.</summary>
    [UnmanagedCallersOnly(EntryPoint = "luna_download_get_speed")]
    public static long GetSpeed()
    {
        try { return NetManager.Instance.Speed; }
        catch { return 0; }
    }

    /// <summary>Total number of active download threads/chunks.</summary>
    [UnmanagedCallersOnly(EntryPoint = "luna_download_get_active_threads")]
    public static int GetActiveThreads()
    {
        try { return NetManager.Instance.ThreadCount; }
        catch { return 0; }
    }

    // ========== 错误处理 ==========

    /// <summary>
    /// Get the error message of a task as a UTF-8 string.
    /// The caller must free the returned pointer with luna_free_string.
    /// Returns null if there is no error or the task is unknown.
    /// </summary>
    [UnmanagedCallersOnly(EntryPoint = "luna_download_get_error")]
    public static IntPtr GetError(int taskId)
    {
        try
        {
            if (!Tasks.TryGetValue(taskId, out var handle))
                return IntPtr.Zero;

            var sb = new StringBuilder();
            if (!string.IsNullOrEmpty(handle.ErrorMessage))
                sb.AppendLine(handle.ErrorMessage);
            foreach (var file in handle.Loader.Files)
            {
                foreach (var err in file.Errors)
                    sb.Append('[').Append(file.LocalName).Append("] ").AppendLine(err.Message);
            }
            var msg = sb.ToString().Trim();
            return msg.Length == 0 ? IntPtr.Zero : StringToPtr(msg);
        }
        catch
        {
            return IntPtr.Zero;
        }
    }

    [UnmanagedCallersOnly(EntryPoint = "luna_free_string")]
    public static void FreeString(IntPtr ptr)
    {
        if (ptr != IntPtr.Zero)
            Marshal.FreeCoTaskMem(ptr);
    }

    // ========== 配置 ==========

    [UnmanagedCallersOnly(EntryPoint = "luna_download_set_smart_concurrency")]
    public static void SetSmartConcurrency(int enabled) => DownloadConfig.SmartConcurrency = enabled != 0;

    /// <summary>Max concurrent file downloads per batch (clamped to 1..64).</summary>
    [UnmanagedCallersOnly(EntryPoint = "luna_download_set_thread_limit")]
    public static void SetThreadLimit(int limit)
    {
        try { DownloadConfig.NetTaskThreadLimit = Math.Clamp(limit, 1, 64); }
        catch { /* ignore */ }
    }

    /// <summary>Maximum range connections per file, independent of file concurrency.</summary>
    [UnmanagedCallersOnly(EntryPoint = "luna_download_set_chunk_limit")]
    public static void SetChunkLimit(int limit) => DownloadConfig.PerFileChunkLimit = Math.Clamp(limit, 1, 16);

    /// <summary>Speed limit in bytes/sec. &lt;= 0 means unlimited.</summary>
    [UnmanagedCallersOnly(EntryPoint = "luna_download_set_speed_limit")]
    public static void SetSpeedLimit(long bytesPerSec)
    {
        try { DownloadConfig.NetTaskSpeedLimitHigh = bytesPerSec; }
        catch { /* ignore */ }
    }

    /// <summary>Apply the launcher's proxy configuration to newly started downloads.</summary>
    [UnmanagedCallersOnly(EntryPoint = "luna_download_set_proxy")]
    public static void SetProxy(IntPtr typePtr, IntPtr hostPtr, int port, IntPtr userPtr, IntPtr passwordPtr)
    {
        try
        {
            DownloadConfig.ConfigureProxy(
                Marshal.PtrToStringUTF8(typePtr) ?? "Default",
                Marshal.PtrToStringUTF8(hostPtr) ?? "",
                port,
                Marshal.PtrToStringUTF8(userPtr) ?? "",
                Marshal.PtrToStringUTF8(passwordPtr) ?? "");
            FileDownloader.ReloadProxyHandler();
        }
        catch { /* ignore */ }
    }

    // ========== 内部实现 ==========

    private static int WaitForTask(int taskId)
    {
        try
        {
            if (!Tasks.TryGetValue(taskId, out var handle))
                return 1;
            return handle.Done.Task.GetAwaiter().GetResult();
        }
        catch
        {
            return 1;
        }
    }

    private static void AbortTask(int taskId)
    {
        try
        {
            if (Tasks.TryGetValue(taskId, out var handle))
                handle.Loader.Abort();
        }
        catch { /* best effort */ }
    }

    private static int Register(LoaderDownload loader)
    {
        var handle = new TaskHandle { Loader = loader };
        var id = loader.Uuid;
        loader.StateChanged += (_, newState, _) =>
        {
            if (newState < LoadState.Finished)
                return;

            lock (handle.EventSync)
            {
                if (handle.TerminalEventSent)
                    return;
                handle.TerminalEventSent = true;
                handle.ErrorMessage = loader.Error?.ToString();
                handle.Done.TrySetResult(WaitResultOf(newState));
                var eventType = newState switch
                {
                    LoadState.Finished => EventFinished,
                    LoadState.Failed => EventFailed,
                    _ => EventAborted
                };
                var (downloaded, total, speed, threads) = AggregateStats(loader);
                RaiseEvent(id, eventType, downloaded, total, speed, threads);
            }
        };
        foreach (var file in loader.Files)
        {
            file.ProgressChanged += f =>
            {
                lock (handle.EventSync)
                {
                    if (handle.TerminalEventSent)
                        return;
                    RaiseEvent(id, EventProgress, f.DownloadedBytes, f.TotalSize, f.Speed, f.ActiveThreads);
                }
            };
        }
        Tasks[id] = handle;
        return id;
    }

    private static (long downloaded, long total, long speed, int threads) AggregateStats(LoaderDownload loader)
    {
        long downloaded = 0, total = 0, speed = 0;
        var threads = 0;
        var totalKnown = true;
        foreach (var file in loader.Files)
        {
            downloaded += file.DownloadedBytes;
            if (file.TotalSize >= 0)
                total += file.TotalSize;
            else
                totalKnown = false;
            speed += file.Speed;
            threads += file.ActiveThreads;
        }
        return (downloaded, totalKnown ? total : -1, speed, threads);
    }

    private static int GetTaskState(int taskId)
    {
        try
        {
            if (!Tasks.TryGetValue(taskId, out var handle))
                return -1;
            return MapState(handle.Loader.State);
        }
        catch
        {
            return -1;
        }
    }

    private static double GetTaskProgress(int taskId)
    {
        try
        {
            if (!Tasks.TryGetValue(taskId, out var handle))
                return 0;
            return Math.Clamp(handle.Loader.Progress, 0, 1);
        }
        catch
        {
            return 0;
        }
    }

    private static IntPtr GetTaskProgressDetail(int taskId)
    {
        try
        {
            if (!Tasks.TryGetValue(taskId, out var handle))
                return IntPtr.Zero;

            var sb = new StringBuilder(256);
            sb.Append("{\"state\":").Append(MapState(handle.Loader.State));
            sb.Append(",\"progress\":").Append(handle.Loader.Progress.ToString("R", CultureInfo.InvariantCulture));
            sb.Append(",\"files\":[");
            var first = true;
            foreach (var file in handle.Loader.Files)
            {
                if (!first) sb.Append(',');
                first = false;
                sb.Append("{\"path\":\"").Append(EscapeJson(file.LocalPath)).Append('\"');
                sb.Append(",\"state\":").Append((int)file.State);
                sb.Append(",\"progress\":").Append(file.Progress.ToString("R", CultureInfo.InvariantCulture));
                sb.Append(",\"totalSize\":").Append(file.TotalSize);
                sb.Append(",\"downloaded\":").Append(file.DownloadedBytes);
                sb.Append(",\"transferred\":").Append(file.Transferred);
                sb.Append(",\"speed\":").Append(file.Speed);
                sb.Append(",\"threads\":").Append(file.ActiveThreads);
                // Snapshot the boundaries together so a split cannot leave a gap in the UI.
                if (file.State == NetState.Downloading &&
                    (file.RangeSnapshot?.Invoke() ?? file.Segments?.Where(s => s != null && s.Length > 0)
                        .Select(s => (s.Start, s.Length, s.Position)).ToArray()) is { Length: > 1 } segments)
                {
                    sb.Append(",\"segments\":[");
                    var firstSegment = true;
                    foreach (var segment in segments)
                    {
                        if (!firstSegment) sb.Append(',');
                        firstSegment = false;
                        sb.Append('[').Append(segment.Start).Append(',').Append(segment.Length)
                          .Append(',').Append(Math.Clamp(segment.Position, 0L, segment.Length)).Append(']');
                    }
                    sb.Append(']');
                }
                if (file.Diagnostics)
                    sb.Append(",\"timing\":{\"dnsMs\":").Append(file.DnsMs)
                      .Append(",\"connectMs\":").Append(file.ConnectMs)
                      .Append(",\"firstByteMs\":").Append(file.FirstByteMs)
                      .Append(",\"bodyMs\":").Append(file.BodyMs)
                      .Append(",\"httpMajor\":").Append(file.HttpMajor).Append('}');
                // Match the descriptor order without exposing URLs or headers.
                sb.Append(",\"sourceStatus\":[");
                for (var i = 0; i < file.Urls.Count; ++i)
                {
                    if (i != 0) sb.Append(',');
                    sb.Append(file.SourceStatus.TryGetValue(file.Urls[i], out var code) ? code : 0);
                }
                sb.Append(']');
                sb.Append(",\"hasError\":").Append(file.Errors.Count > 0 ? "true" : "false");
                if (file.Errors.Count > 0)
                    sb.Append(",\"error\":\"").Append(EscapeJson(file.Errors[0].Message)).Append('"');
                sb.Append('}');
            }
            sb.Append("]}");
            return StringToPtr(sb.ToString());
        }
        catch
        {
            return IntPtr.Zero;
        }
    }

    private static int MapState(LoadState state) => state switch
    {
        LoadState.Waiting or LoadState.Loading => 0,
        LoadState.Finished => 1,
        LoadState.Failed => 2,
        LoadState.Aborted => 3,
        _ => -1
    };

    private static int WaitResultOf(LoadState state) => state switch
    {
        LoadState.Finished => 0,
        LoadState.Aborted => 2,
        _ => 1
    };

    private static IntPtr StringToPtr(string value) => Marshal.StringToCoTaskMemUTF8(value);

    private static string EscapeJson(string value)
    {
        var sb = new StringBuilder(value.Length + 8);
        foreach (var c in value)
        {
            switch (c)
            {
                case '\\': sb.Append("\\\\"); break;
                case '"': sb.Append("\\\""); break;
                case '\n': sb.Append("\\n"); break;
                case '\r': sb.Append("\\r"); break;
                case '\t': sb.Append("\\t"); break;
                default:
                    if (c < ' ')
                        sb.Append("\\u").Append(((int)c).ToString("x4", CultureInfo.InvariantCulture));
                    else
                        sb.Append(c);
                    break;
            }
        }
        return sb.ToString();
    }

}
