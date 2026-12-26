using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace ClawPal.Companion;

// Lightweight, strictly read-only LAN HTTP server exposing sanitized Antigravity & Gemini
// metadata for optional local display plugins (which cannot read PC telemetry directly
// under Plugin API 1.1). Never exposes the pairing token, prompts, transcripts, or credentials.
internal sealed class AgentStatusServer(
    Func<string> getToken,
    Func<ExternalAgentStats?> getAntigravity,
    Func<ExternalAgentStats?> getGemini,
    Func<bool> getGeminiDesktop,
    Func<bool> getGeminiHookInstalled,
    int port = AgentStatusServer.DefaultPort) : IDisposable
{
    internal const int DefaultPort = 42172;
    private const int MaxRequestBytes = 2048;
    private TcpListener? listener;

    internal int BoundPort => listener?.LocalEndpoint is IPEndPoint ep ? ep.Port : port;

    internal static string AccessKey(string token) =>
        Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(token + "|agents-plugin")))[..16].ToLowerInvariant();

    internal static string BuildLocalUrl(string localIp, string token) =>
        $"http://{localIp}:{DefaultPort}/a?k={AccessKey(token)}";

    internal static bool IsAllowedClient(IPAddress address)
    {
        if (address.IsIPv4MappedToIPv6) address = address.MapToIPv4();
        return IPAddress.IsLoopback(address) || Protocol.IsLanAddress(address);
    }

    internal void Start()
    {
        listener = new TcpListener(IPAddress.Any, port);
        listener.Start(8);
    }

    internal async Task RunAsync(CancellationToken cancellationToken)
    {
        if (listener is null)
        {
            try { Start(); }
            catch (SocketException error)
            {
                Log.Write($"Agent status server unavailable on port {port}: {error.SocketErrorCode}");
                return;
            }
        }
        var activeListener = listener!;
        Log.Write($"Agent status server listening on LAN port {BoundPort}.");
        using var clientSlots = new SemaphoreSlim(8, 8);
        using var reg = cancellationToken.Register(() => { try { activeListener.Stop(); } catch (SocketException) { } catch (ObjectDisposedException) { } });
        while (!cancellationToken.IsCancellationRequested)
        {
            TcpClient? client = null;
            try
            {
                client = await activeListener.AcceptTcpClientAsync(cancellationToken);
                if (!clientSlots.Wait(0))
                {
                    client.Dispose();
                    continue;
                }
                _ = HandleClientAsync(client, clientSlots, cancellationToken);
            }
            catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
            {
                client?.Dispose();
                break;
            }
            catch (ObjectDisposedException)
            {
                client?.Dispose();
                break;
            }
            catch (SocketException)
            {
                client?.Dispose();
                if (cancellationToken.IsCancellationRequested) break;
                await Task.Delay(250, cancellationToken);
            }
        }
    }

    private async Task HandleClientAsync(TcpClient client, SemaphoreSlim clientSlots, CancellationToken cancellationToken)
    {
        using var owned = client;
        try
        {
            if (owned.Client.RemoteEndPoint is not IPEndPoint remote || !IsAllowedClient(remote.Address)) return;
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
            timeout.CancelAfter(TimeSpan.FromSeconds(3));
            using var stream = owned.GetStream();

            var buffer = new byte[MaxRequestBytes];
            int total = 0;
            int headerEnd = -1;
            while (total < buffer.Length)
            {
                int read = await stream.ReadAsync(buffer.AsMemory(total, buffer.Length - total), timeout.Token);
                if (read == 0) return;
                total += read;
                headerEnd = FindHeaderEnd(buffer.AsSpan(0, total));
                if (headerEnd >= 0) break;
            }
            if (headerEnd < 0) { await WriteResponseAsync(stream, 400, "Bad Request", [], timeout.Token); return; }

            var requestText = Encoding.ASCII.GetString(buffer, 0, headerEnd);
            int lineEnd = requestText.IndexOf('\n');
            var requestLine = (lineEnd >= 0 ? requestText[..lineEnd] : requestText).Trim();
            var parts = requestLine.Split(' ', StringSplitOptions.RemoveEmptyEntries);
            if (parts.Length < 2) { await WriteResponseAsync(stream, 400, "Bad Request", [], timeout.Token); return; }
            if (!parts[0].Equals("GET", StringComparison.Ordinal))
            {
                await WriteResponseAsync(stream, 405, "Method Not Allowed", [], timeout.Token);
                return;
            }

            string target = parts[1];
            int q = target.IndexOf('?');
            string path = q >= 0 ? target[..q] : target;
            if (!path.Equals("/a", StringComparison.Ordinal))
            {
                await WriteResponseAsync(stream, 404, "Not Found", [], timeout.Token);
                return;
            }

            string query = q >= 0 ? target[(q + 1)..] : "";
            string? suppliedKey = ExtractQueryParam(query, "k");
            string token = getToken();
            if (string.IsNullOrEmpty(token) || suppliedKey is null || !Protocol.IsLowerHex(suppliedKey, 16))
            {
                await WriteResponseAsync(stream, 403, "Forbidden", [], timeout.Token);
                return;
            }
            var expectedBytes = Encoding.ASCII.GetBytes(AccessKey(token));
            var suppliedBytes = Encoding.ASCII.GetBytes(suppliedKey);
            if (!CryptographicOperations.FixedTimeEquals(expectedBytes, suppliedBytes))
            {
                await WriteResponseAsync(stream, 403, "Forbidden", [], timeout.Token);
                return;
            }

            byte[] json = BuildPayloadBytes();
            await WriteResponseAsync(stream, 200, "OK", json, timeout.Token);
        }
        catch (Exception error) when (error is IOException or SocketException or OperationCanceledException or ObjectDisposedException) { }
        catch (Exception error) { Log.Write("Agent status client error: " + error.GetType().Name); }
        finally { clientSlots.Release(); }
    }

    internal byte[] BuildPayloadBytes()
    {
        var ag = getAntigravity() ?? ExternalAgentStats.Empty(false, "closed");
        var gm = getGemini() ?? ExternalAgentStats.Empty(false, "closed");
        var payload = new
        {
            ag = new
            {
                running = ag.Running,
                working = ag.WorkingCount,
                total = ag.TotalCount,
                status = ag.Status,
                age_s = ag.AgeS,
                items = ag.Items.Take(3).Select(i => new
                {
                    title = MusicContract.LimitText(i.Title, 48),
                    project = MusicContract.LimitText(i.Project, 24),
                    state = i.State,
                    age_s = i.AgeS
                })
            },
            gm = new
            {
                running = gm.Running,
                desktop = getGeminiDesktop(),
                cli_hook = getGeminiHookInstalled(),
                working = gm.WorkingCount,
                total = gm.TotalCount,
                status = gm.Status,
                age_s = gm.AgeS,
                items = gm.Items.Take(3).Select(i => new
                {
                    title = MusicContract.LimitText(i.Title, 48),
                    project = MusicContract.LimitText(i.Project, 24),
                    state = i.State,
                    age_s = i.AgeS
                })
            }
        };
        return JsonSerializer.SerializeToUtf8Bytes(payload, Protocol.Json);
    }

    private static int FindHeaderEnd(ReadOnlySpan<byte> data)
    {
        for (int i = 0; i + 3 < data.Length; i++)
            if (data[i] == '\r' && data[i + 1] == '\n' && data[i + 2] == '\r' && data[i + 3] == '\n') return i;
        for (int i = 0; i + 1 < data.Length; i++)
            if (data[i] == '\n' && data[i + 1] == '\n') return i;
        return -1;
    }

    private static string? ExtractQueryParam(string query, string key)
    {
        foreach (var pair in query.Split('&', StringSplitOptions.RemoveEmptyEntries))
        {
            int eq = pair.IndexOf('=');
            if (eq > 0 && pair[..eq] == key) return pair[(eq + 1)..];
        }
        return null;
    }

    private static async Task WriteResponseAsync(NetworkStream stream, int statusCode, string reason, byte[] body, CancellationToken cancellationToken)
    {
        var header = Encoding.ASCII.GetBytes(
            $"HTTP/1.1 {statusCode} {reason}\r\n" +
            $"Content-Type: application/json; charset=utf-8\r\n" +
            $"Content-Length: {body.Length}\r\n" +
            $"Cache-Control: no-store\r\n" +
            $"Connection: close\r\n\r\n");
        await stream.WriteAsync(header, cancellationToken);
        if (body.Length > 0) await stream.WriteAsync(body, cancellationToken);
        await stream.FlushAsync(cancellationToken);
    }

    public void Dispose()
    {
        try { listener?.Stop(); } catch (SocketException) { } catch (ObjectDisposedException) { }
    }
}
