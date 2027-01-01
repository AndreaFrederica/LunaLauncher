using System.Net.Http;
using Downloader;

namespace Luna.Download;

/// <summary>
/// Core file downloader with multi-URL fallback, chunked parallel download, and resume support.
/// Wraps the Downloader NuGet library.
/// </summary>
public static partial class FileDownloader
{
    private static SocketsHttpHandler SharedHttpHandler = CreateHttpHandler();

    private static HttpMessageInvoker SourceTransport = new(CreateSourceHandler());

    private static HttpMessageInvoker HttpTransport = CreateHttpTransport();

    private static readonly HttpMessageInvoker GatewayTransport = CreateHttpTransport(true);

    private static SocketsHttpHandler CreateSourceHandler()
    {
        var handler = CreateHttpHandler(false);
        handler.AutomaticDecompression = System.Net.DecompressionMethods.GZip | System.Net.DecompressionMethods.Deflate;
        return handler;
    }

    private static HttpMessageInvoker CreateHttpTransport(bool gateway = false)
    {
        var handler = CreateHttpHandler(false);
        if (gateway)
        {
            handler.UseProxy = false;
            handler.Proxy = null;
        }
        handler.AutomaticDecompression = System.Net.DecompressionMethods.All;
        return new HttpMessageInvoker(handler);
    }

    internal static HttpClient CreateReadClient(Uri source, IReadOnlyDictionary<string, string> fields, bool gateway, bool followRedirects = true) =>
        new(new SourceHandler(source, fields, gateway ? GatewayTransport : Volatile.Read(ref HttpTransport), gateway, followRedirects: followRedirects))
        {
            Timeout = Timeout.InfiniteTimeSpan,
            DefaultRequestVersion = System.Net.HttpVersion.Version20,
            DefaultVersionPolicy = HttpVersionPolicy.RequestVersionOrLower,
        };

    private static SocketsHttpHandler CreateHttpHandler(bool followRedirects = true)
    {
        var handler = new SocketsHttpHandler
        {
            AllowAutoRedirect = followRedirects,
            UseCookies = followRedirects,
            MaxConnectionsPerServer = 64,
            PooledConnectionLifetime = TimeSpan.FromMinutes(10),
            PooledConnectionIdleTimeout = TimeSpan.FromMinutes(2),
            EnableMultipleHttp2Connections = true,
        };
        DownloadConfig.ApplyProxy(handler);
        return handler;
    }

    internal static void ReloadProxyHandler()
    {
        // Active downloads retain their handler. New downloads atomically pick up the new proxy.
        Interlocked.Exchange(ref HttpTransport, CreateHttpTransport());
        Interlocked.Exchange(ref SharedHttpHandler, CreateHttpHandler());
        Interlocked.Exchange(ref SourceTransport, new HttpMessageInvoker(CreateSourceHandler()));
    }

    /// <summary>
    /// Optional: provide a custom HttpClient factory. If null, uses default HttpClient.
    /// Signature: (url) => HttpClient
    /// </summary>
    public static Func<string, HttpClient>? HttpClientFactory { get; set; }

    public static async Task DownloadAsync(string url, string localPath,
        bool useBrowserUserAgent = false, string customUserAgent = "",
        CancellationToken cancellationToken = default,
        bool enableParallelChunks = true, DownloadFile? trackedFile = null)
    {
        await DownloadCoreAsync([url], localPath, useBrowserUserAgent, customUserAgent,
            cancellationToken, enableParallelChunks, trackedFile).ConfigureAwait(false);
    }

    public static async Task DownloadAsync(IEnumerable<string> urls, string localPath,
        bool useBrowserUserAgent = false, string customUserAgent = "",
        CancellationToken cancellationToken = default,
        bool enableParallelChunks = true, DownloadFile? trackedFile = null)
    {
        await DownloadCoreAsync(urls, localPath, useBrowserUserAgent, customUserAgent,
            cancellationToken, enableParallelChunks, trackedFile).ConfigureAwait(false);
    }

    public static void DownloadSync(string url, string localPath,
        bool useBrowserUserAgent = false, string customUserAgent = "")
    {
        DownloadAsync(url, localPath, useBrowserUserAgent, customUserAgent).GetAwaiter().GetResult();
    }

    public static void DownloadSync(IEnumerable<string> urls, string localPath,
        bool useBrowserUserAgent = false, string customUserAgent = "")
    {
        DownloadAsync(urls, localPath, useBrowserUserAgent, customUserAgent).GetAwaiter().GetResult();
    }

    private static async Task DownloadCoreAsync(IEnumerable<string> urls, string localPath,
        bool useBrowserUserAgent, string customUserAgent,
        CancellationToken cancellationToken, bool enableParallelChunks, DownloadFile? trackedFile)
    {
        var urlList = urls.Where(url => !string.IsNullOrWhiteSpace(url)).Distinct().ToList();
        if (urlList.Count == 0)
            throw new ArgumentException("未提供可用的下载地址", nameof(urls));

        Directory.CreateDirectory(Path.GetDirectoryName(localPath)
            ?? throw new ArgumentException("下载路径无效", nameof(localPath)));

        Exception? lastException = null;
        foreach (var url in urlList)
        {
            try
            {
                await DownloadSingleAsync(url, localPath, useBrowserUserAgent, customUserAgent,
                    cancellationToken, enableParallelChunks, trackedFile).ConfigureAwait(false);
                if (trackedFile?.Check?.Check(localPath) is string validationError)
                    throw new IOException($"下载文件校验失败：{validationError}");
                return;
            }
            catch (OperationCanceledException)
            {
                CleanupTempFiles(localPath);
                throw;
            }
            catch (Exception ex)
            {
                lastException = ex;
                // A failed source must not leave resumable bytes for a different
                // source, especially after a checksum mismatch.
                CleanupTempFiles(localPath);
                LogHelper.Log(ex, $"[Download] 下载失败，尝试下一个源：{url}");
            }
        }

        CleanupTempFiles(localPath);
        throw new IOException($"下载失败：{localPath}", lastException);
    }

    private static async Task DownloadSingleAsync(string url, string localPath,
        bool useBrowserUserAgent, string customUserAgent,
        CancellationToken cancellationToken, bool enableParallelChunks, DownloadFile? trackedFile)
    {
        LogHelper.Log($"[Download] 开始下载：{url} -> {localPath}");
        if (trackedFile != null) trackedFile.Segments = null;
        await using var sampler = trackedFile?.BeginProgressNotifications();

        bool resuming = trackedFile?.ResumePath is string saved && File.Exists(saved + ".map");
        if (!resuming && trackedFile is { SkipProbe: true, TotalSize: >= 0 } && trackedFile.SourceHeaders.ContainsKey(url))
        {
            try { await DirectGet(url, localPath, trackedFile, cancellationToken); }
            catch (OperationCanceledException ex) when (!cancellationToken.IsCancellationRequested)
            { throw new TimeoutException("Download timed out", ex); }
            return;
        }

        var chunkCount = enableParallelChunks ? Math.Clamp(DownloadConfig.PerFileChunkLimit, 1, 16) : 1;
        var route = Uri.TryCreate(url, UriKind.Absolute, out var origin) &&
                    origin is { Scheme: "https", IdnHost: "edge.forgecdn.net" }
            ? new ForgeRoute() : null;
        if (trackedFile != null && trackedFile.SourceHeaders.ContainsKey(url) &&
            (resuming || trackedFile.TotalSize != 0) &&
            !File.Exists(localPath + DownloadConfig.NetDownloadEnd))
        {
            using var client = GetHttpClient(url, trackedFile, route);
            try
            {
                await DownloadRanges(client, url, localPath, trackedFile, chunkCount, cancellationToken);
            }
            catch (OperationCanceledException ex) when (!cancellationToken.IsCancellationRequested)
            {
                throw new TimeoutException("Download timed out", ex);
            }
            finally
            {
                trackedFile.RangeSnapshot = null;
                trackedFile.ActiveThreads = 0;
            }
            return;
        }
        var configuration = new DownloadConfiguration
        {
            ChunkCount = chunkCount,
            ParallelCount = chunkCount,
            ParallelDownload = chunkCount > 1,
            MaximumBytesPerSecond = DownloadConfig.NetTaskSpeedLimitHigh > 0 ? DownloadConfig.NetTaskSpeedLimitHigh : 0,
            MaxTryAgainOnFailure = 0,
            BlockTimeout = trackedFile?.TimeoutMs ?? 60000,
            DownloadFileExtension = DownloadConfig.NetDownloadEnd,
            EnableAutoResumeDownload = true,
            CustomHttpClientFactory = () => GetHttpClient(url, trackedFile, route),
            MinimumSizeOfChunking = 1024 * 1024L,
            MaximumMemoryBufferBytes = 256L * 1024 * 1024,
        };

        using var downloader = new DownloadService(configuration);
        using var cancelReg = cancellationToken.Register(() =>
        {
            try { downloader.CancelAsync(); } catch { }
        });

        var tcs = new TaskCompletionSource<bool>();


        void UpdateDownloadStat(DownloadProgressChangedEventArgs args)
        {
            if (trackedFile is null) return;
            trackedFile.Segments = downloader.Package?.Chunks;
            trackedFile.State = NetState.Downloading;

            // Downloader may report TotalBytesToReceive = 0/-1 before the response
            // headers are fully processed; Package.TotalFileSize is authoritative
            // once known.
            var total = downloader.Package?.TotalFileSize ?? 0;
            if (total <= 0)
                total = args.TotalBytesToReceive;
            if (total > 0)
            {
                trackedFile.TotalSize = Math.Max(trackedFile.TotalSize, total);
                trackedFile.IsUnknownSize = false;
            }

            var received = Math.Max(trackedFile.DownloadedBytes, args.ReceivedBytesSize);
            trackedFile.RecordBytes(received - trackedFile.DownloadedBytes);
            trackedFile.DownloadedBytes = received;
            trackedFile.ActiveThreads = Math.Max(0, args.ActiveChunks);
        }

        var bodyWatch = new System.Diagnostics.Stopwatch();
        downloader.DownloadStarted += (_, args) =>
        {
            if (trackedFile is null) return;
            trackedFile.State = NetState.Reading;
            var total = args.TotalBytesToReceive;
            if (total > 0)
            {
                trackedFile.TotalSize = Math.Max(trackedFile.TotalSize, total);
                trackedFile.IsUnknownSize = false;
            }
            trackedFile.DownloadedBytes = 0;
            trackedFile.Speed = 0;
            trackedFile.ActiveThreads = 0;
            bodyWatch.Restart();
        };
        downloader.DownloadProgressChanged += (_, args) => UpdateDownloadStat(args);
        // Chunk events carry per-range counters, not file totals.
        downloader.DownloadFileCompleted += (_, args) =>
        {
            if (trackedFile is not null && !args.Cancelled && args.Error is null)
            {
                trackedFile.BodyMs = bodyWatch.ElapsedMilliseconds;
                trackedFile.ActiveThreads = 0;
                trackedFile.DownloadedBytes = Math.Max(trackedFile.DownloadedBytes, trackedFile.TotalSize);
            }

            if (args.Cancelled)
                tcs.TrySetCanceled();
            else if (args.Error != null)
                tcs.TrySetException(args.Error);
            else
                tcs.TrySetResult(true);
        };

        try
        {
            await downloader.DownloadFileTaskAsync(url, localPath, cancellationToken).ConfigureAwait(false);
            await tcs.Task.ConfigureAwait(false);

            var tempPath = localPath + DownloadConfig.NetDownloadEnd;
            if (!File.Exists(localPath) && File.Exists(tempPath))
            {
                for (var retry = 0; retry < 5; retry++)
                {
                    try { File.Move(tempPath, localPath, true); break; }
                    catch (IOException) { Thread.Sleep(100); }
                }
            }
            if (!File.Exists(localPath))
                throw new IOException($"下载未产生任何文件：{localPath}");

            LogHelper.Log($"[Download] 下载成功：{localPath}");
        }
        catch (TaskCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            throw new OperationCanceledException(cancellationToken);
        }
        catch (TaskCanceledException ex)
        {
            throw new TimeoutException($"下载超时（{url}）", ex);
        }
        catch (OperationCanceledException)
        {
            throw;
        }
        catch (Exception ex)
        {
            throw new IOException($"下载失败：{url}", ex);
        }
    }

    private static async Task DirectGet(string url, string path, DownloadFile file, CancellationToken token)
    {
        var route = new Uri(url) is { Scheme: "https", IdnHost: "edge.forgecdn.net" } ? new ForgeRoute() : null;
        using var client = GetHttpClient(url, file, route);
        using var response = await client.GetAsync(url, HttpCompletionOption.ResponseHeadersRead, token);
        await CopyResponse(client, response, path, file, url, token);
    }

    private static async Task CopyResponse(HttpClient client, HttpResponseMessage initial, string path,
                                           DownloadFile file, string url, CancellationToken token)
    {
        initial.EnsureSuccessStatusCode();
        var response = initial;
        var temp = file.ResumePath ?? path;
        var identity = ResumeIdentity(file, url, response.Headers.ETag);
        if (file.ResumePath != null) TryDeleteFile(temp + ".map");
        await using var output = new FileStream(temp, FileMode.Create, FileAccess.Write, FileShare.None, 65536, true);
        var buffer = new byte[65536];
        file.State = NetState.Downloading;
        file.ActiveThreads = 1;
        file.DownloadedBytes = 0;
        var watch = System.Diagnostics.Stopwatch.StartNew();
        long transferred = 0;
        try
        {
            for (int attempt = 0; ; attempt++)
            {
                using var idle = CancellationTokenSource.CreateLinkedTokenSource(token);
                var input = await response.Content.ReadAsStreamAsync(idle.Token);
                long since = watch.ElapsedMilliseconds, baseline = transferred;
                bool recover = file.SlowTakeover && attempt < 2;
                while (true)
                {
                    idle.CancelAfter(recover ? file.ReadTimeoutMs : file.TimeoutMs);
                    int count;
                    try { count = await input.ReadAsync(buffer, idle.Token); }
                    catch (OperationCanceledException) when (recover && !token.IsCancellationRequested && idle.IsCancellationRequested)
                    {
                        break;
                    }
                    idle.CancelAfter(Timeout.Infinite);
                    if (count == 0)
                    {
                        if (file.TotalSize >= 0 && file.DownloadedBytes != file.TotalSize)
                            throw new IOException("Incomplete download");
                        file.BodyMs = watch.ElapsedMilliseconds;
                        await output.DisposeAsync();
                        if (file.ResumePath != null) File.Move(temp, path, true);
                        return;
                    }
                    if (file.TotalSize >= 0 && file.DownloadedBytes + count > file.TotalSize)
                        throw new IOException("Response exceeds expected file size");
                    await output.WriteAsync(buffer.AsMemory(0, count), token);
                    file.DownloadedBytes += count;
                    file.RecordBytes(count);
                    transferred += count;
                    var limit = DownloadConfig.NetTaskSpeedLimitHigh;
                    if (limit > 0)
                    {
                        var delay = transferred * 1000.0 / limit - watch.Elapsed.TotalMilliseconds;
                        if (delay > 0) await Task.Delay(TimeSpan.FromMilliseconds(delay), token);
                    }
                    long elapsed = watch.ElapsedMilliseconds - since;
                    if (elapsed < 10000) continue;
                    if (recover && limit <= 0 && file.DownloadedBytes != file.TotalSize &&
                        (transferred - baseline) * 1000.0 < file.SlowKiB * 1024.0 * elapsed)
                        break;
                    baseline = transferred;
                    since = watch.ElapsedMilliseconds;
                }

                // Reconnect serially, including when the user requested a single connection.
                var tag = response.Headers.ETag;
                bool acceptsRanges = !response.Headers.AcceptRanges.Contains("none");
                response.Dispose();
                using var request = new HttpRequestMessage(HttpMethod.Get, url)
                {
                    Version = client.DefaultRequestVersion,
                    VersionPolicy = client.DefaultVersionPolicy
                };
                long offset = file.DownloadedBytes;
                bool resume = identity != null && offset > 0 && file.TotalSize > offset && acceptsRanges;
                if (resume)
                {
                    request.Headers.Range = new System.Net.Http.Headers.RangeHeaderValue(offset, file.TotalSize - 1);
                    request.Headers.AcceptEncoding.ParseAdd("identity");
                    if (tag is { IsWeak: false }) request.Headers.IfRange = new System.Net.Http.Headers.RangeConditionHeaderValue(tag);
                }
                response = await client.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, token);
                if (response.StatusCode == System.Net.HttpStatusCode.PartialContent)
                {
                    var range = response.Content.Headers.ContentRange;
                    if (!resume || range?.Unit != "bytes" || range.From != offset ||
                        range.To != file.TotalSize - 1 || range.Length != file.TotalSize ||
                        (tag is { IsWeak: false } && response.Headers.ETag is { } current && !tag.Equals(current)))
                        throw new IOException("Invalid resumed response");
                }
                else if (response.StatusCode == System.Net.HttpStatusCode.OK)
                {
                    // A server ignoring Range sent the whole file. Never append it to a prefix.
                    output.SetLength(0);
                    output.Position = 0;
                    file.DownloadedBytes = 0;
                    identity = ResumeIdentity(file, url, response.Headers.ETag);
                }
                else throw new IOException("Unexpected download response");
            }
        }
        catch
        {
            if (file.ResumePath != null && file.TotalSize > file.DownloadedBytes && file.DownloadedBytes > 0)
                SaveParts(temp, identity, file.TotalSize, [new Part(0, file.TotalSize) { Next = file.DownloadedBytes }]);
            throw;
        }
        finally { response.Dispose(); }
    }

    private static void CleanupTempFiles(string localPath)
    {
        TryDeleteFile(localPath);
        TryDeleteFile(localPath + DownloadConfig.NetDownloadEnd);
    }

    private static void TryDeleteFile(string path)
    {
        for (var retry = 0; retry < 5; retry++)
        {
            try
            {
                if (File.Exists(path)) File.Delete(path);
                return;
            }
            catch (IOException) { Thread.Sleep(100); }
        }
    }

    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, long> Http1Until = new();
    private static readonly AsyncLocal<DownloadFile?> CurrentFile = new();
    private sealed class NetworkEvents : System.Diagnostics.Tracing.EventListener
    {
        internal static readonly NetworkEvents Instance = new();
        protected override void OnEventSourceCreated(System.Diagnostics.Tracing.EventSource source)
        {
            if (source.Name is "System.Net.NameResolution" or "System.Net.Sockets")
                EnableEvents(source, System.Diagnostics.Tracing.EventLevel.Informational);
        }
        protected override void OnEventWritten(System.Diagnostics.Tracing.EventWrittenEventArgs e)
        {
            if (CurrentFile.Value is not { } file) return;
            var now = Environment.TickCount64;
            switch (e.EventName)
            {
                case "ResolutionStart": file.DnsStart = now; break;
                case "ResolutionStop" when file.DnsStart > 0: file.DnsMs = now - file.DnsStart; break;
                case "ConnectStart": file.ConnectStart = now; break;
                case "ConnectStop" when file.ConnectStart > 0: file.ConnectMs = now - file.ConnectStart; break;
            }
        }
    }

    // Downloader creates separate requests for probes, ranges and retries. Inject
    // headers on each send, before the pooled transport sees the request.
    // Shared by the probe and chunks of one attempt only. Redirect URLs may expire.
    private sealed class ForgeRoute
    {
        public volatile Uri? Destination;
    }

    private sealed class SourceHandler(Uri source, IReadOnlyDictionary<string, string> fields,
                                       HttpMessageInvoker transport, bool gateway = false, DownloadFile? file = null, string? key = null,
                                       ForgeRoute? route = null, bool followRedirects = true) : HttpMessageHandler
    {
        protected override async Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken token)
        {
            var target = request.RequestUri ?? throw new InvalidOperationException("Missing download URL");
            bool resolveEdge = route != null && target == source && request.Method == HttpMethod.Get;
            if (resolveEdge && route!.Destination is { } destination)
                target = destination;
            bool plainGet = false;
            for (int redirects = 0; ; ++redirects)
            {
                using var outgoing = new HttpRequestMessage(request.Method, target)
                {
                    Version = request.Version,
                    VersionPolicy = request.VersionPolicy,
                };
                var sameOrigin = source.Scheme == target.Scheme && source.IdnHost == target.IdnHost && source.Port == target.Port;
                foreach (var header in request.Headers)
                {
                    if (fields.ContainsKey(header.Key) || header.Key.Equals("Host", StringComparison.OrdinalIgnoreCase)) continue;
                    if (!sameOrigin && header.Key.ToLowerInvariant() is not ("range" or "if-range" or "accept" or "user-agent")) continue;
                    outgoing.Headers.TryAddWithoutValidation(header.Key, header.Value);
                }
                foreach (var field in fields)
                    if (sameOrigin || field.Key.Equals("User-Agent", StringComparison.OrdinalIgnoreCase))
                        if (!outgoing.Headers.TryAddWithoutValidation(field.Key, field.Value))
                            throw new InvalidOperationException("Unsupported download header");

                // Forge's redirect endpoint rejects Range. Rebuild the original headers on the next hop.
                bool resolving = resolveEdge && target == source && outgoing.Headers.Range != null;
                if (plainGet || resolving)
                    outgoing.Headers.Range = null;
                if (resolving)
                    outgoing.Headers.IfRange = null;
                if (file != null && file.Language.Length > 0 && !outgoing.Headers.Contains("Accept-Language"))
                    outgoing.Headers.TryAddWithoutValidation("Accept-Language", file.Language);
                var authority = target.Authority;
                if (file != null && Http1Until.TryGetValue(authority, out var until) && until > Environment.TickCount64)
                {
                    outgoing.Version = System.Net.HttpVersion.Version11;
                    outgoing.VersionPolicy = HttpVersionPolicy.RequestVersionExact;
                }
                using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
                if (file != null) timeout.CancelAfter(file.ReadTimeoutMs);
                HttpResponseMessage response;
                var start = Environment.TickCount64;
                if (file?.Diagnostics == true)
                {
                    _ = NetworkEvents.Instance;
                    CurrentFile.Value = file;
                }
                try
                {
                    response = await transport.SendAsync(outgoing, timeout.Token).ConfigureAwait(false);
                }
                catch (HttpRequestException ex) when (file != null && outgoing.Version.Major == 2 &&
                    ex.HttpRequestError is HttpRequestError.HttpProtocolError or HttpRequestError.VersionNegotiationError)
                {
                    Http1Until[authority] = Environment.TickCount64 + 300000;
                    --redirects;
                    continue;
                }
                finally { CurrentFile.Value = null; }
                if (file?.Diagnostics == true)
                {
                    file.FirstByteMs = Environment.TickCount64 - start;
                    file.HttpMajor = response.Version.Major;
                }
                // A zero-byte-offset probe can be rejected even when a full GET works.
                // Never replace a resume or chunk request with the entire body.
                if (file != null && !plainGet && outgoing.Method == HttpMethod.Get &&
                    outgoing.Headers.Range?.ToString() == "bytes=0-0" &&
                    (int)response.StatusCode is 400 or 416)
                {
                    response.Dispose();
                    plainGet = true;
                    --redirects;
                    continue;
                }
                if (!followRedirects || (int)response.StatusCode is not (301 or 302 or 303 or 307 or 308) ||
                    response.Headers.Location is not { } location)
                {
                    if (file != null && key != null)
                        file.SourceStatus[key] = (int)response.StatusCode;
                    if (file != null && !response.IsSuccessStatusCode)
                    {
                        using (response)
                            response.EnsureSuccessStatusCode();
                    }
                    if (resolving && request.Headers.Range?.ToString() != "bytes=0-0")
                    {
                        response.Dispose();
                        throw new HttpRequestException("Expected a redirect before downloading a ForgeCDN range");
                    }
                    if (resolveEdge && target != source)
                        route!.Destination = target;
                    response.RequestMessage = outgoing;
                    return response;
                }
                response.Dispose();
                var next = new Uri(target, location);
                if (gateway || redirects >= 10 || next.UserInfo.Length != 0 || next.Scheme is not ("http" or "https") ||
                    (target.Scheme == "https" && next.Scheme != "https"))
                    throw new HttpRequestException("Invalid download redirect");
                target = next;
            }
        }
    }

    private static HttpClient GetHttpClient(string url, DownloadFile? file, ForgeRoute? route = null)
    {
        if (file != null && file.SourceHeaders.TryGetValue(url, out var fields))
            return new HttpClient(new SourceHandler(new Uri(url), fields, Volatile.Read(ref SourceTransport), file: file, key: url, route: route))
            {
                DefaultRequestVersion = System.Net.HttpVersion.Version20,
                DefaultVersionPolicy = HttpVersionPolicy.RequestVersionOrLower,
            };
        if (HttpClientFactory is not null)
            return HttpClientFactory(url);

        return new HttpClient(Volatile.Read(ref SharedHttpHandler), disposeHandler: false)
        {
            DefaultRequestVersion = System.Net.HttpVersion.Version20,
            DefaultVersionPolicy = HttpVersionPolicy.RequestVersionOrLower,
        };
    }
}
