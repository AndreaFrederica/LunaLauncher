// SPDX-License-Identifier: GPL-3.0-only
using System.Collections.Concurrent;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using System.Threading.Channels;

namespace Luna.Download;

// Separate handle space from LoaderDownload. Only the caller thread reads the
// queue; workers never retain native pointers or invoke Qt during shutdown.
internal sealed class HttpTransfer
{
    private static readonly ConcurrentDictionary<int, HttpTransfer> Active = new();
    private static int nextId;
    private readonly CancellationTokenSource stop = new();
    private readonly Channel<byte[]> chunks = Channel.CreateBounded<byte[]>(4);
    private string? headers;
    private bool sentHeaders;
    private int terminal;

    [UnmanagedCallersOnly(EntryPoint = "luna_http_start")]
    public static int Start(IntPtr spec)
    {
        int id = 0;
        try
        {
            var json = Marshal.PtrToStringUTF8(spec);
            if (json == null) return 0;
            var transfer = new HttpTransfer();
            id = Interlocked.Increment(ref nextId);
            if (id <= 0 || !Active.TryAdd(id, transfer)) return 0;
            _ = Task.Run(() => transfer.Run(json));
            return id;
        }
        catch { ReleaseCore(id); return 0; }
    }

    private async Task Run(string json)
    {
        int result = -3;
        try
        {
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            var url = new Uri(root.GetProperty("url").GetString()!);
            if (url.Scheme is not ("http" or "https") || url.UserInfo.Length != 0) return;
            bool gateway = root.TryGetProperty("gateway", out var local) && local.GetBoolean();
            if (gateway && (url.Host != "127.0.0.1" || url.Scheme != "http" ||
                            !url.AbsolutePath.StartsWith("/cache/", StringComparison.Ordinal))) return;
            var fields = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (var h in root.GetProperty("headers").EnumerateObject())
            {
                var value = h.Value.GetString()!;
                if (value.Contains('\r') || value.Contains('\n') ||
                    h.Name.ToLowerInvariant() is "host" or "cookie" or "proxy-authorization" or "transfer-encoding") return;
                fields.Add(h.Name, value);
            }
            int timeout = root.GetProperty("timeout").GetInt32();
            if (timeout <= 0) timeout = 60000;
            var token = stop.Token;
            // The updater reads the canonical release tag from the first Location header.
            bool follow = !root.TryGetProperty("followRedirects", out var redirects) || redirects.GetBoolean();
            using var client = FileDownloader.CreateReadClient(url, fields, gateway, follow);
            stop.CancelAfter(timeout);
            using var response = await client.GetAsync(url, HttpCompletionOption.ResponseHeadersRead, token);
            using var metadata = new MemoryStream();
            using (var writer = new Utf8JsonWriter(metadata))
            {
                writer.WriteStartObject();
                writer.WriteNumber("status", (int)response.StatusCode);
                writer.WriteString("url", response.RequestMessage?.RequestUri?.AbsoluteUri);
                writer.WriteStartObject("headers");
                foreach (var h in response.Headers.NonValidated.Concat(response.Content.Headers.NonValidated))
                    if (!h.Key.Equals("Set-Cookie", StringComparison.OrdinalIgnoreCase))
                        writer.WriteString(h.Key, h.Value.ToString());
                writer.WriteEndObject();
                writer.WriteEndObject();
            }
            Volatile.Write(ref headers, Encoding.UTF8.GetString(metadata.GetBuffer(), 0, (int)metadata.Length));
            if (response.IsSuccessStatusCode)
            {
                using var stream = await response.Content.ReadAsStreamAsync(token);
                var buffer = new byte[65536];
                while (true)
                {
                    stop.CancelAfter(timeout);
                    int size = await stream.ReadAsync(buffer, token);
                    if (size == 0) break;
                    stop.CancelAfter(Timeout.Infinite); // consumer backpressure is not a stalled network
                    await chunks.Writer.WriteAsync(buffer[..size], token);
                }
            }
            result = -1;
        }
        catch (OperationCanceledException) { result = -2; }
        catch (Exception) { result = stop.IsCancellationRequested ? -2 : -3; }
        finally
        {
            Volatile.Write(ref terminal, result);
            stop.Dispose();
        }
    }

    // 0=pending, positive=body bytes, -1=end, -2=timeout, -3=error,
    // -4=UTF-8 response metadata (caller releases via luna_free_string).
    [UnmanagedCallersOnly(EntryPoint = "luna_http_read")]
    public static unsafe int Read(int id, IntPtr buffer, int capacity, IntPtr* metadata)
    {
        try
        {
            if (!Active.TryGetValue(id, out var transfer) || metadata == null || buffer == IntPtr.Zero || capacity < 65536)
                return -3;
            // Acquire terminal first: never report EOF before draining the last block.
            int state = Volatile.Read(ref transfer.terminal);
            if (Interlocked.Exchange(ref transfer.headers, null) is { } json)
            {
                transfer.sentHeaders = true;
                *metadata = Marshal.StringToCoTaskMemUTF8(json);
                return -4;
            }
            if (!transfer.sentHeaders) return state;
            if (transfer.chunks.Reader.TryRead(out var block))
            {
                Marshal.Copy(block, 0, buffer, block.Length);
                return block.Length;
            }
            return state;
        }
        catch { return -3; }
    }

    private static void ReleaseCore(int id)
    {
        try
        {
            if (Active.TryRemove(id, out var transfer)) transfer.stop.Cancel();
        }
        catch (ObjectDisposedException) { } // already completed
        catch (Exception) { } // never unwind through native callers
    }

    [UnmanagedCallersOnly(EntryPoint = "luna_http_release")]
    public static void Release(int id) => ReleaseCore(id);

    internal static void Shutdown()
    {
        foreach (var id in Active.Keys) ReleaseCore(id);
    }
}
