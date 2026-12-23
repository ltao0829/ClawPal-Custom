using System.Net;
using System.Net.Http.Headers;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace ClawPal.Companion;

public sealed record PairingDevice(IPAddress Address, string DeviceId, string BoardId, string Name)
{
    public override string ToString() => $"{Name} ({Address}) · {DeviceId[..6]}";
}

public sealed record PairingResult(string Token, string DeviceId, string BoardId, string Address);

public static class WirelessPairing
{
    public static byte[] DiscoveryRequest(string nonce) =>
        Encoding.ASCII.GetBytes("BUDDYOS_PAIR_DISCOVER_V1 " + nonce);

    public static PairingDevice? ParsePairHello(ReadOnlySpan<byte> payload, IPAddress sender, string nonce)
    {
        if (payload.Length > 512 || !Protocol.IsLanAddress(sender)) return null;
        try
        {
            using var doc = JsonDocument.Parse(payload.ToArray());
            var root = doc.RootElement;
            if (root.GetProperty("type").GetString() != "buddy.pair_hello" ||
                root.GetProperty("v").GetInt32() != 1 ||
                root.GetProperty("port").GetInt32() != Protocol.MonitorPort ||
                root.GetProperty("nonce").GetString() != nonce) return null;
            var id = root.GetProperty("id").GetString();
            var name = root.GetProperty("name").GetString() ?? "ClawPal";
            var board = root.TryGetProperty("board", out var b) ? b.GetString() ?? BoardCatalog.DefaultId : BoardCatalog.DefaultId;
            return Protocol.IsLowerHex(id, 12) ? new PairingDevice(sender, id!, board, name) : null;
        }
        catch (Exception e) when (e is JsonException or InvalidOperationException or KeyNotFoundException)
        {
            return null;
        }
    }

    public static byte[] ExportUncompressedPoint(ECDiffieHellman ecdh)
    {
        var p = ecdh.ExportParameters(false).Q;
        if (p.X is null || p.Y is null || p.X.Length != 32 || p.Y.Length != 32)
            throw new CryptographicException("Invalid P-256 public key.");
        var point = new byte[65];
        point[0] = 0x04;
        Buffer.BlockCopy(p.X, 0, point, 1, 32);
        Buffer.BlockCopy(p.Y, 0, point, 33, 32);
        return point;
    }

    public static ECDiffieHellman ImportUncompressedPoint(byte[] point)
    {
        if (point.Length != 65 || point[0] != 0x04)
            throw new CryptographicException("Invalid uncompressed P-256 point.");
        var parameters = new ECParameters
        {
            Curve = ECCurve.NamedCurves.nistP256,
            Q = new ECPoint { X = point[1..33], Y = point[33..65] }
        };
        return ECDiffieHellman.Create(parameters);
    }

    public static byte[] DeriveKey(byte[] sharedSecret, string pin)
    {
        var info = Encoding.UTF8.GetBytes("clawpal-pair-v1");
        var pinBytes = Encoding.UTF8.GetBytes(pin);
        var buf = new byte[sharedSecret.Length + pinBytes.Length + info.Length];
        Buffer.BlockCopy(sharedSecret, 0, buf, 0, sharedSecret.Length);
        Buffer.BlockCopy(pinBytes, 0, buf, sharedSecret.Length, pinBytes.Length);
        Buffer.BlockCopy(info, 0, buf, sharedSecret.Length + pinBytes.Length, info.Length);
        try { return SHA256.HashData(buf); }
        finally { CryptographicOperations.ZeroMemory(buf); }
    }

    public static string DecryptToken(byte[] key, byte[] iv, byte[] ciphertext, byte[] tag, string deviceId)
    {
        var plain = new byte[ciphertext.Length];
        var aad = Encoding.UTF8.GetBytes(deviceId);
        using var gcm = new AesGcm(key, 16);
        gcm.Decrypt(iv, ciphertext, tag, plain, aad);
        try
        {
            var token = Encoding.ASCII.GetString(plain);
            if (!Protocol.IsLowerHex(token, 64))
                throw new CryptographicException("Decrypted pairing token has invalid format.");
            return token;
        }
        finally { CryptographicOperations.ZeroMemory(plain); }
    }

    public static async Task<List<PairingDevice>> DiscoverAsync(CancellationToken cancellationToken)
    {
        var found = new Dictionary<string, PairingDevice>(StringComparer.Ordinal);
        using var udp = new UdpClient(AddressFamily.InterNetwork);
        udp.EnableBroadcast = true;
        udp.Client.Bind(new IPEndPoint(IPAddress.Any, 0));
        var nonce = Protocol.NewNonce();
        var request = DiscoveryRequest(nonce);
        foreach (var target in Connection.BroadcastAddresses().Distinct())
        {
            try { await udp.SendAsync(request, new IPEndPoint(target, Protocol.DiscoveryPort), cancellationToken); }
            catch (SocketException) { }
        }
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        timeout.CancelAfter(TimeSpan.FromMilliseconds(2500));
        try
        {
            while (true)
            {
                var packet = await udp.ReceiveAsync(timeout.Token);
                if (packet.RemoteEndPoint.Port != Protocol.DiscoveryPort) continue;
                if (ParsePairHello(packet.Buffer, packet.RemoteEndPoint.Address, nonce) is { } dev)
                    found[dev.DeviceId] = dev;
            }
        }
        catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested) { }
        return found.Values.ToList();
    }

    public static async Task<PairingResult> PairAsync(PairingDevice device, string rawPin, string hostName, CancellationToken cancellationToken)
    {
        var pin = rawPin.Replace(" ", "").Trim();
        if (pin.Length != 6 || !pin.All(char.IsDigit))
            throw new ArgumentException("请输入板子屏幕上显示的 6 位数字配对码。");

        var cleanHost = string.IsNullOrWhiteSpace(hostName) ? Environment.MachineName : hostName.Trim();
        if (cleanHost.Length > 32) cleanHost = cleanHost[..32];

        using var ecdh = ECDiffieHellman.Create(ECCurve.NamedCurves.nistP256);
        var pubHex = Convert.ToHexString(ExportUncompressedPoint(ecdh)).ToLowerInvariant();
        var macHex = Convert.ToHexString(HMACSHA256.HashData(
            Encoding.UTF8.GetBytes(pin),
            Encoding.UTF8.GetBytes($"{pubHex}|{device.DeviceId}"))).ToLowerInvariant();

        using var http = new HttpClient(new HttpClientHandler { UseProxy = false, AllowAutoRedirect = false })
        {
            Timeout = TimeSpan.FromSeconds(10)
        };

        var exchangeBody = JsonSerializer.Serialize(new { pub = pubHex, mac = macHex, host = cleanHost });
        using var exchangeReq = new StringContent(exchangeBody, Encoding.UTF8, "application/json");
        using var exchangeResp = await http.PostAsync($"http://{device.Address}:{Protocol.MonitorPort}/pair/exchange", exchangeReq, cancellationToken);
        var exchangeJson = await exchangeResp.Content.ReadAsStringAsync(cancellationToken);

        if (exchangeResp.StatusCode == HttpStatusCode.Unauthorized)
        {
            int remaining = 0;
            try
            {
                using var errDoc = JsonDocument.Parse(exchangeJson);
                if (errDoc.RootElement.TryGetProperty("remaining", out var r)) remaining = r.GetInt32();
            }
            catch (JsonException) { }
            throw new InvalidOperationException(remaining > 0 ? $"配对码错误，还剩 {remaining} 次机会。" : "配对码错误。");
        }
        if (exchangeResp.StatusCode == HttpStatusCode.Forbidden)
        {
            throw new InvalidOperationException(exchangeJson.Contains("locked", StringComparison.OrdinalIgnoreCase)
                ? "连续输错 3 次，板子已锁定本次配对。请在板子上重新点击「+ 无线配对」。"
                : "配对窗口已关闭或超时，请在板子上点击「+ 无线配对」。");
        }
        if (!exchangeResp.IsSuccessStatusCode)
            throw new IOException($"配对失败（HTTP {(int)exchangeResp.StatusCode}）。");

        using var doc = JsonDocument.Parse(exchangeJson);
        var root = doc.RootElement;
        var boardPub = Convert.FromHexString(root.GetProperty("pub").GetString()!);
        var iv = Convert.FromHexString(root.GetProperty("iv").GetString()!);
        var ct = Convert.FromHexString(root.GetProperty("ct").GetString()!);
        var tag = Convert.FromHexString(root.GetProperty("tag").GetString()!);
        var boardId = root.TryGetProperty("board", out var bd) ? bd.GetString() ?? device.BoardId : device.BoardId;

        string newToken;
        using (var boardKey = ImportUncompressedPoint(boardPub))
        {
            var shared = ecdh.DeriveRawSecretAgreement(boardKey.PublicKey);
            var key = DeriveKey(shared, pin);
            CryptographicOperations.ZeroMemory(shared);
            try { newToken = DecryptToken(key, iv, ct, tag, device.DeviceId); }
            finally { CryptographicOperations.ZeroMemory(key); }
        }

        var proofHex = Convert.ToHexString(HMACSHA256.HashData(
            Encoding.UTF8.GetBytes(newToken),
            Encoding.UTF8.GetBytes($"pair-finish|{device.DeviceId}"))).ToLowerInvariant();
        var finishBody = JsonSerializer.Serialize(new { proof = proofHex, host = cleanHost });
        using var finishReq = new StringContent(finishBody, Encoding.UTF8, "application/json");
        using var finishResp = await http.PostAsync($"http://{device.Address}:{Protocol.MonitorPort}/pair/finish", finishReq, cancellationToken);
        if (!finishResp.IsSuccessStatusCode)
        {
            var errText = await finishResp.Content.ReadAsStringAsync(cancellationToken);
            if (finishResp.StatusCode == HttpStatusCode.Conflict && errText.Contains("full", StringComparison.OrdinalIgnoreCase))
                throw new InvalidOperationException("板子上的主机槽位已满（4/4），请先在板子上删除一台旧电脑。");
            throw new IOException($"确认配对失败（HTTP {(int)finishResp.StatusCode}）。");
        }

        return new PairingResult(newToken, device.DeviceId, boardId, device.Address.ToString());
    }
}

internal sealed class WirelessPairDialog : Form
{
    private readonly ChoiceBox devices = new();
    private readonly ClawTextField pinBox = new() { PlaceholderText = "例如 482915" };
    private readonly ClawTextField nameBox = new();
    private readonly Label statusLabel = ClawTheme.Label("1. 请在板子右上角点击 Wi-Fi/连接状态 →「+ 无线配对」", 420, ClawTheme.Small, false, 40);
    private readonly ClawButton scanBtn = new() { Text = "重新扫描" };
    private readonly ClawButton pairBtn = new() { Text = "开始配对", Primary = true, Enabled = false };
    public PairingResult? Result { get; private set; }

    public WirelessPairDialog()
    {
        Text = "无线配对 ClawPal";
        Font = ClawTheme.Font();
        BackColor = ClawTheme.Screen;
        ForeColor = ClawTheme.Ink;
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = false;
        MinimizeBox = false;
        StartPosition = FormStartPosition.CenterParent;
        ClientSize = new(500, 380);

        nameBox.Text = Environment.MachineName;

        var layout = new ClawStack { Dock = DockStyle.Fill, Padding = new Padding(24), Gap = 14, BackColor = ClawTheme.Screen };
        layout.Add(ClawTheme.Label("无线配对已有板子（免 USB）", 440, ClawTheme.Head, true, 28));
        layout.Add(statusLabel);

        layout.Add(ClawTheme.Label("发现的板子", 440, ClawTheme.Small, true, 20));
        var devRow = new ClawRow { StackBelow = 0 };
        devRow.Add(devices, 316);
        devRow.Add(scanBtn, 120);
        layout.Add(devRow);

        layout.Add(ClawTheme.Label("板子上的 6 位配对码", 440, ClawTheme.Small, true, 20));
        layout.Add(pinBox);

        layout.Add(ClawTheme.Label("本机显示名称", 440, ClawTheme.Small, true, 20));
        layout.Add(nameBox);

        var btnRow = new ClawRow { StackBelow = 0 };
        var cancelBtn = new ClawButton { Text = "取消" };
        cancelBtn.Click += (_, _) => DialogResult = DialogResult.Cancel;
        btnRow.Add(cancelBtn, 120);
        btnRow.Add(pairBtn, 160);
        layout.Add(btnRow, 8);

        Controls.Add(layout);

        scanBtn.Click += async (_, _) => await ScanAsync();
        devices.SelectedIndexChanged += (_, _) => pairBtn.Enabled = devices.SelectedItem is PairingDevice;
        pairBtn.Click += async (_, _) => await PairNowAsync();
        Shown += async (_, _) => await ScanAsync();
    }

    private async Task ScanAsync()
    {
        scanBtn.Enabled = false;
        pairBtn.Enabled = false;
        statusLabel.ForeColor = ClawTheme.Muted;
        statusLabel.Text = "正在局域网扫描已开启配对窗口的板子...";
        try
        {
            using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(4));
            var list = await WirelessPairing.DiscoverAsync(cts.Token);
            devices.Items.Clear();
            foreach (var d in list) devices.Items.Add(d);
            if (list.Count > 0)
            {
                devices.SelectedIndex = 0;
                statusLabel.Text = $"已找到 {list.Count} 台等待配对的板子，请输入 6 位配对码。";
                pairBtn.Enabled = true;
            }
            else
            {
                statusLabel.ForeColor = ClawTheme.Warning;
                statusLabel.Text = "未发现处于配对状态的板子。请确认已点击板端「+ 无线配对」且在同一局域网。";
            }
        }
        catch (Exception e)
        {
            statusLabel.ForeColor = ClawTheme.Warning;
            statusLabel.Text = "扫描失败：" + e.Message;
        }
        finally
        {
            if (!IsDisposed) scanBtn.Enabled = true;
        }
    }

    private async Task PairNowAsync()
    {
        if (devices.SelectedItem is not PairingDevice dev) return;
        pairBtn.Enabled = false;
        scanBtn.Enabled = false;
        statusLabel.ForeColor = ClawTheme.Muted;
        statusLabel.Text = "正在加密交换配对密钥...";
        try
        {
            using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(15));
            Result = await WirelessPairing.PairAsync(dev, pinBox.Text, nameBox.Text, cts.Token);
            DialogResult = DialogResult.OK;
        }
        catch (Exception e)
        {
            statusLabel.ForeColor = ClawTheme.Warning;
            statusLabel.Text = e.Message;
            if (!IsDisposed)
            {
                pairBtn.Enabled = true;
                scanBtn.Enabled = true;
            }
        }
    }
}
