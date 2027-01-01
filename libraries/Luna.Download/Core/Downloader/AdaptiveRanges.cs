using System.Net;
using System.Net.Http.Headers;

namespace Luna.Download;

public static partial class FileDownloader
{
    private const int MinimumPart = 1024 * 1024;

    private static string? ResumeIdentity(DownloadFile file, string url, EntityTagHeaderValue? tag)
    {
        if (file.Check?.Hash is { Length: > 0 } hash) return "hash:" + hash;
        if (tag is not { IsWeak: false }) return null;
        // Keep signed URLs out of the checkpoint.
        return Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(
            System.Text.Encoding.UTF8.GetBytes(url + "\n" + tag)));
    }

    private static void SaveParts(string path, string? identity, long total, List<Part> parts)
    {
        if (identity == null || !parts.Any(p => p.Next > p.Start)) return;
        try
        {
            using var writer = new BinaryWriter(File.Create(path + ".map"));
            writer.Write(identity);
            writer.Write(total);
            writer.Write(parts.Count);
            foreach (var p in parts)
            {
                writer.Write(p.Start);
                writer.Write(p.Next);
                writer.Write(p.End);
            }
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            LogHelper.Log(ex, "Cannot save download checkpoint");
        }
    }

    private static List<Part> LoadParts(string path, string? identity, long total)
    {
        var map = path + ".map";
        if (!File.Exists(map)) return [];
        try
        {
            if (identity == null || !File.Exists(path)) return [];
            var length = new FileInfo(path).Length;
            using var reader = new BinaryReader(File.OpenRead(map));
            if (length > total || reader.ReadString() != identity || reader.ReadInt64() != total) return [];
            int count = reader.ReadInt32();
            if (count < 1 || count > 65536 || reader.BaseStream.Length - reader.BaseStream.Position != count * 24) return [];
            var parts = new List<Part>();
            long cursor = 0;
            for (int i = 0; i < count; i++)
            {
                long start = reader.ReadInt64(), next = reader.ReadInt64(), end = reader.ReadInt64();
                if (start != cursor || end <= start || end > total || next < start || next > end ||
                    (next > start && next > length)) return [];
                parts.Add(new Part(start, end) { Next = next });
                cursor = end;
            }
            return cursor == total ? parts : [];
        }
        catch (Exception ex) when (ex is IOException or FormatException or UnauthorizedAccessException)
        {
            return [];
        }
        finally { TryDeleteFile(map); }
    }

    // Half-open intervals. Only the owner advances Next. Idle workers can shorten End.
    private sealed class Part(long start, long end)
    {
        public readonly long Start = start;
        public long Next = start;
        public long End = end;
    }

    private static async Task DownloadRanges(HttpClient client, string url, string path, DownloadFile file,
                                             int limit, CancellationToken token)
    {
        using var stop = CancellationTokenSource.CreateLinkedTokenSource(token);
        EntityTagHeaderValue? tag = null;
        async Task<HttpResponseMessage> Get(long start, long end, CancellationToken ct)
        {
            using var request = new HttpRequestMessage(HttpMethod.Get, url)
            {
                Version = client.DefaultRequestVersion,
                VersionPolicy = client.DefaultVersionPolicy
            };
            request.Headers.Range = new RangeHeaderValue(start, end - 1);
            request.Headers.AcceptEncoding.ParseAdd("identity");
            if (tag != null) request.Headers.IfRange = new RangeConditionHeaderValue(tag);
            return await client.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, ct);
        }

        long total;
        using (var probe = await Get(0, 1, stop.Token))
        {
            if (probe.StatusCode == HttpStatusCode.OK)
            {
                if (file.TotalSize < 0 && probe.Content.Headers.ContentLength is long size)
                {
                    file.TotalSize = size;
                    file.IsUnknownSize = false;
                }
                await CopyResponse(client, probe, path, file, url, token);
                return;
            }
            if (probe.StatusCode != HttpStatusCode.PartialContent ||
                probe.Content.Headers.ContentRange is not { Unit: "bytes", From: 0, To: 0, Length: long length } ||
                length <= 0 || (file.TotalSize >= 0 && file.TotalSize != length))
                throw new IOException("Invalid range probe response");
            total = length;
            if (probe.Headers.ETag is { IsWeak: false } strong) tag = strong;
        }

        file.TotalSize = total;
        file.IsUnknownSize = false;
        file.DownloadedBytes = 0;
        file.Speed = 0;
        int count = (int)Math.Clamp(total / MinimumPart, 1L, limit);
        if (file.SingleSmall && total <= 4 * MinimumPart) count = 1;
        var temp = file.ResumePath ?? path + DownloadConfig.NetDownloadEnd;
        var identity = ResumeIdentity(file, url, tag);
        var parts = file.ResumePath == null ? new List<Part>() : LoadParts(temp, identity, total);
        bool resumed = parts.Count != 0;
        if (!resumed)
            for (int i = 0; i < count; i++)
                parts.Add(new Part(total / count * i, i == count - 1 ? total : total / count * (i + 1)));
        var pending = new Queue<Part>(parts.Where(p => p.Next < p.End));
        var initial = new List<Part>();
        while (initial.Count < count && pending.TryDequeue(out var part)) initial.Add(part);
        var restored = parts.Sum(p => p.Next - p.Start);
        file.DownloadedBytes = restored;
        file.RangeSnapshot = () =>
        {
            lock (parts) return parts.Select(p => (p.Start, p.End - p.Start, p.Next - p.Start)).ToArray();
        };
        file.ActiveThreads = initial.Count;
        file.State = NetState.Downloading;
        var watch = System.Diagnostics.Stopwatch.StartNew();
        const int bufferSize = 65536;
        using var output = File.OpenHandle(temp, resumed ? FileMode.Open : FileMode.Create, FileAccess.Write, FileShare.None,
                                           FileOptions.Asynchronous | FileOptions.RandomAccess);

        Part? SplitLargest()
        {
            lock (parts)
            {
                if (pending.TryDequeue(out var queued)) return queued;
                var owner = parts.MaxBy(p => p.End - p.Next)!;
                long remaining = owner.End - owner.Next;
                if (remaining < 2 * MinimumPart)
                {
                    file.ActiveThreads--;
                    return null;
                }
                var tail = new Part(owner.Next + remaining / 2, owner.End);
                owner.End = tail.Start;
                parts.Insert(parts.IndexOf(owner) + 1, tail);
                return tail;
            }
        }

        async Task<HttpResponseMessage> OpenRange(Part part, CancellationToken ct)
        {
            long end;
            lock (parts) end = part.End;
            var start = part.Next;
            var response = await Get(start, end, ct);
            var range = response.Content.Headers.ContentRange;
            if (response.StatusCode == HttpStatusCode.PartialContent && range?.Unit == "bytes" &&
                range.From == start && range.To == end - 1 && range.Length == total &&
                (tag == null || response.Headers.ETag == null || tag.Equals(response.Headers.ETag)))
                return response;
            response.Dispose();
            throw new IOException("Range response does not match the requested file interval");
        }

        // Both streams start at Next. Only the winner hands bytes to the single writer.
        async Task<(HttpResponseMessage Response, int Bytes)> Race(Part part, HttpResponseMessage original,
                                                                   Memory<byte> buffer, CancellationTokenSource idle, int timeout)
        {
            using var challenger = CancellationTokenSource.CreateLinkedTokenSource(stop.Token);
            challenger.CancelAfter(5000);
            using var incumbent = CancellationTokenSource.CreateLinkedTokenSource(idle.Token);
            var scratch = new byte[buffer.Length];
            var sample = Math.Min(8192, buffer.Length);
            HttpResponseMessage? replacement = null;
            async Task<int> Challenge()
            {
                replacement = await OpenRange(part, challenger.Token);
                var stream = await replacement.Content.ReadAsStreamAsync(challenger.Token);
                return await stream.ReadAtLeastAsync(scratch, sample, cancellationToken: challenger.Token);
            }

            // The incumbent can still be making slow progress while a challenger fails.
            // Reset the inactivity timer on every read, not just after a full sample.
            async Task<int> KeepReading()
            {
                var stream = await original.Content.ReadAsStreamAsync(incumbent.Token);
                int received = 0;
                while (received < sample)
                {
                    int n = await stream.ReadAsync(buffer[received..], incumbent.Token);
                    if (n == 0) throw new EndOfStreamException("Incomplete range response");
                    idle.CancelAfter(timeout);
                    received += n;
                    if (challenger.IsCancellationRequested) break;
                }
                return received;
            }
            var current = KeepReading();
            var next = Challenge();
            try
            {
                var first = await Task.WhenAny(current, next);
                if (first == current && current.IsCompletedSuccessfully)
                    return (original, await current);
                int bytes;
                try { bytes = await next; }
                catch (Exception ex) when (ex is IOException or HttpRequestException or OperationCanceledException)
                {
                    challenger.Cancel();
                    return (original, await current);
                }
                incumbent.Cancel();
                await ((Task)current).ConfigureAwait(ConfigureAwaitOptions.SuppressThrowing);
                scratch.AsMemory(0, bytes).CopyTo(buffer);
                original.Dispose();
                var winner = replacement!;
                replacement = null;
                return (winner, bytes);
            }
            finally
            {
                challenger.Cancel();
                await ((Task)next).ConfigureAwait(ConfigureAwaitOptions.SuppressThrowing);
                replacement?.Dispose();
            }
        }

        async Task Transfer(Part part, byte[] buffer)
        {
            const int idleLimit = 15000;
            const int maxAttempts = 2;
            int attempts = 0;
            var response = await OpenRange(part, stop.Token);
            var idle = CancellationTokenSource.CreateLinkedTokenSource(stop.Token);
            long since = watch.ElapsedMilliseconds, baseline = part.Next;
            try
            {
                while (true)
                {
                    int wanted;
                    lock (parts) wanted = (int)Math.Min(buffer.Length, part.End - part.Next);
                    if (wanted == 0) return;
                    long elapsed = watch.ElapsedMilliseconds - since;
                    bool enabled = file.SlowTakeover && attempts < maxAttempts;
                    bool race = false, reconnect = false;
                    if (elapsed >= 10000)
                    {
                        if (enabled && DownloadConfig.NetTaskSpeedLimitHigh <= 0 &&
                            (part.Next - baseline) * 1000.0 < file.SlowKiB * 1024.0 * elapsed)
                        {
                            lock (parts)
                            {
                                if (file.ActiveThreads < limit)
                                {
                                    file.ActiveThreads++;
                                    race = true;
                                }
                                else reconnect = true;
                            }
                        }
                        baseline = part.Next;
                        since = watch.ElapsedMilliseconds;
                    }
                    if (reconnect)
                    {
                        attempts++;
                        response.Dispose();
                        response = await OpenRange(part, stop.Token);
                        since = watch.ElapsedMilliseconds;
                        continue;
                    }
                    int timeout = enabled && (file.TimeoutMs < 0 || file.TimeoutMs > idleLimit)
                        ? idleLimit : file.TimeoutMs;
                    idle.CancelAfter(timeout);
                    int n;
                    try
                    {
                        if (race)
                        {
                            attempts++;
                            try { (response, n) = await Race(part, response, buffer.AsMemory(0, wanted), idle, timeout); }
                            finally { lock (parts) file.ActiveThreads--; }
                            since = watch.ElapsedMilliseconds;
                        }
                        else
                        {
                            var stream = await response.Content.ReadAsStreamAsync(idle.Token);
                            n = await stream.ReadAsync(buffer.AsMemory(0, wanted), idle.Token);
                        }
                    }
                    catch (OperationCanceledException) when (idle.IsCancellationRequested &&
                        !stop.IsCancellationRequested && file.SlowTakeover && attempts < maxAttempts)
                    {
                        attempts++;
                        response.Dispose();
                        response = await OpenRange(part, stop.Token);
                        idle.Dispose();
                        idle = CancellationTokenSource.CreateLinkedTokenSource(stop.Token);
                        since = watch.ElapsedMilliseconds;
                        baseline = part.Next;
                        continue;
                    }
                    idle.CancelAfter(Timeout.Infinite);
                    if (n == 0) throw new EndOfStreamException("Incomplete range response");
                    // A split leaves at least 1 MiB with the owner, so an in-flight
                    // 64 KiB read/write always remains entirely inside its interval.
                    await RandomAccess.WriteAsync(output, buffer.AsMemory(0, n), part.Next, stop.Token);
                    double delay = 0;
                    lock (parts)
                    {
                        part.Next += n;
                        file.DownloadedBytes += n;
                        var now = watch.ElapsedMilliseconds;
                        file.RecordBytes(n);
                        if (DownloadConfig.NetTaskSpeedLimitHigh is > 0 and var cap)
                            delay = (file.DownloadedBytes - restored) * 1000.0 / cap - now;
                    }
                    if (delay > 0) await Task.Delay(TimeSpan.FromMilliseconds(delay), stop.Token);
                }
            }
            finally
            {
                idle.Dispose();
                response.Dispose();
            }
        }

        async Task Worker(Part? part)
        {
            try
            {
                var buffer = new byte[bufferSize];
                while (part != null)
                {
                    await Transfer(part, buffer);
                    part = SplitLargest();
                }
            }
            catch
            {
                stop.Cancel();
                throw;
            }
        }

        try
        {
            await Task.WhenAll(initial.Select(Worker));
        }
        catch
        {
            // All workers have stopped and Next advances only after a successful positional write.
            if (file.ResumePath != null) SaveParts(temp, identity, total, parts);
            throw;
        }
        token.ThrowIfCancellationRequested();
        if (file.DownloadedBytes != total) throw new IOException("Incomplete segmented download");
        file.BodyMs = watch.ElapsedMilliseconds;
        output.Dispose();
        File.Move(temp, path, true);
        if (file.ResumePath != null) TryDeleteFile(temp + ".map");
    }
}
