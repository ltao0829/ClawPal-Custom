using ClawPal.Companion;
using System.Text.Json;

// Config recovery, the installed-apps entry, CPU sensor choice and how long a Claude
// permission prompt stays "waiting".
internal static class CompanionChecks
{
    internal static int Run(string directory)
    {
        int count=0;
        void Check(bool ok,string label){if(!ok)throw new Exception(label);count++;Console.WriteLine("PASS: "+label);}

        var folder=Path.Combine(directory,"config-recovery-"+Guid.NewGuid().ToString("N"));Directory.CreateDirectory(folder);
        var path=Path.Combine(folder,"config.json");
        File.WriteAllText(path,"{\"DeviceId\":\"001122334455\",\"Paused\":tru");
        try{Configuration.LoadFrom(path,recover:false);Check(false,"hook processes leave a damaged config alone");}
        catch(JsonException){Check(File.Exists(path),"hook processes leave a damaged config alone");}
        var recovered=Configuration.LoadFrom(path);
        var aside=Directory.GetFiles(folder,"config.json.damaged-*");
        Check(!File.Exists(path)&&aside.Length==1&&File.ReadAllText(aside[0]).EndsWith("tru"),"a damaged config is moved aside, not deleted");
        Check(recovered.Token.Length==0&&!recovered.SetupComplete&&recovered.DeviceId.Length==0&&Configuration.Recovered,"a damaged config returns to setup");
        File.WriteAllText(path,"{\"DeviceId\":\"001122334455\",\"SetupComplete\":false}");
        Check(Configuration.LoadFrom(path).DeviceId=="001122334455"&&File.Exists(path),"a valid config still loads");
        Directory.Delete(folder,true);

        var exe=@"D:\Profiles\Example User\.clawpal\app\ClawPal.Companion.exe";
        var entry=Uninstaller.Entry(exe,"1.2.3",5_000_000);
        Check((string)entry["UninstallString"]=="\""+exe+"\" --uninstall"&&(string)entry["QuietUninstallString"]=="\""+exe+"\" --uninstall --quiet","uninstall commands quote the per-user path");
        Check((string)entry["DisplayVersion"]=="1.2.3"&&(int)entry["EstimatedSize"]==4882&&(int)entry["NoModify"]==1&&(string)entry["InstallLocation"]==Path.GetDirectoryName(exe),"installed-apps entry describes this version and folder");
        Check(StartupContract.Origin(["--uninstall"])=="uninstall","uninstall launches are logged as such");

        Check(SensorContract.PickCpu([("GPU Temperature",70),("CPU Core #1",55),("CPU Package",61.26)])==61.3,"CPU package temperature is preferred and rounded");
        Check(SensorContract.PickCpu([("Core Max",58),("Core (Tctl/Tdie)",63)])==63,"AMD control temperature wins over per-core maxima");
        Check(SensorContract.PickCpu([("CPU Package",0),("CPU Package",double.NaN),("Core Max",130)]) is null,"implausible readings are ignored");
        Check(SensorContract.PickCpu([("Motherboard",40),("GPU Hot Spot",80)]) is null,"other sensors are never reported as the CPU");

        var now=DateTimeOffset.FromUnixTimeSeconds(1800000000);
        ClaudeSession Session(string state,DateTimeOffset at)=>new("s1","Task","Project",state,at,at,123,456,false,CodexWindow.Empty,CodexWindow.Empty,at);
        Check(ClaudeContract.Snapshot([Session("waiting",now)],now.AddMinutes(10),_=>true).Activity!.Items[0].State=="waiting","a permission prompt keeps waiting while nobody answers");
        Check(ClaudeContract.Snapshot([Session("waiting",now)],now.AddMinutes(31),_=>true).Activity!.Items[0].State=="unknown","a forgotten prompt stops alerting after half an hour");
        Check(ClaudeContract.Snapshot([Session("working",now)],now.AddMinutes(3),_=>true).Activity!.Items[0].State=="unknown","silent work still expires after two minutes");
        Check(ClaudeContract.Snapshot([Session("waiting",now)],now,_=>false).Activity!.Items[0].State=="unknown","a closed session never waits");

        Check(ExternalAgentContract.ParseWorkspaceProject("[\"file:///c%3A/Users/dev/Desktop\"]")=="Desktop","Antigravity workspace URI parses to basename");
        Check(ExternalAgentContract.ParseTimestamp("2026-12-21 06:20:38.0154049+00:00") is { Year: 2026, Month: 12, Day: 21 },"Antigravity UTC timestamp parses");
        Check(ExternalAgentContract.MapAntigravityState("CASCADE_RUN_STATUS_RUNNING",1,0,10)=="working","running Antigravity task maps to working");
        Check(ExternalAgentContract.MapAntigravityState("CASCADE_RUN_STATUS_RUNNING",1,0,300)=="unknown","stale running Antigravity task expires to unknown");
        Check(ExternalAgentContract.MapAntigravityState("CASCADE_RUN_STATUS_IDLE",0,1,10)=="interrupted","killed Antigravity task maps to interrupted");
        var agStats=ExternalAgentContract.BuildAntigravityStats(true,[
            new("id-1","Build firmware","[\"file:///d%3A/Workspace/ClawPal\"]","CASCADE_RUN_STATUS_RUNNING",1,0,now.AddSeconds(-5).ToString("O")),
            new("id-2","Old chat","[\"file:///c%3A/Users/dev/Desktop\"]","CASCADE_RUN_STATUS_IDLE",0,0,now.AddMinutes(-10).ToString("O"))
        ],now);
        Check(agStats.Running && agStats.Available && agStats.WorkingCount==1 && agStats.TotalCount==2 && agStats.Items[0].Project=="ClawPal" && agStats.Items[0].State=="working","Antigravity metadata builds live stats");

        using var hookDoc=JsonDocument.Parse("{\"session_id\":\"gem-123\",\"hook_event_name\":\"BeforeTool\",\"session_name\":\"Fix build\",\"cwd\":\"D:\\\\Workspace\\\\ClawPal\"}");
        var gemSession=ExternalAgentContract.ObserveGeminiHook(hookDoc.RootElement,null,now,42,99);
        Check(gemSession is { Id: "gem-123", State: "working", Project: "ClawPal", Title: "Fix build" },"Gemini BeforeTool hook updates session state");
        var gemStats=ExternalAgentContract.BuildGeminiStats(false,[gemSession!],now.AddSeconds(10),_=>true);
        Check(gemStats.Running && gemStats.WorkingCount==1 && gemStats.Status=="local","live Gemini CLI session reports running");

        var gemDir=Path.Combine(directory,"gemini-hook-test-"+Guid.NewGuid().ToString("N"));
        var gemCfg=Path.Combine(gemDir,".gemini");var gemBridge=Path.Combine(gemDir,"bridge");
        Directory.CreateDirectory(gemCfg);
        File.WriteAllText(Path.Combine(gemCfg,"settings.json"),"{\"theme\":\"dark\",\"hooks\":{\"BeforeTool\":[{\"hooks\":[{\"type\":\"command\",\"command\":\"echo other\"}]}]}}");
        GeminiBridge.InstallAt(gemCfg,gemBridge,@"C:\ClawPal\ClawPal.Companion.exe");
        Check(GeminiBridge.IsInstalledAt(gemCfg),"GeminiBridge installs hook into settings.json");
        GeminiBridge.UninstallAt(gemCfg);
        var restored=File.ReadAllText(Path.Combine(gemCfg,"settings.json"));
        Check(!GeminiBridge.IsInstalledAt(gemCfg)&&restored.Contains("echo other")&&restored.Contains("\"theme\""),"GeminiBridge uninstall removes only ClawPal hooks and preserves user settings");
        Directory.Delete(gemDir,true);

        var bigSample=new PcStats("pc.stats",1,1,"PC",123,new(10,null,"CPU"),new(10,null,100,8000,"GPU"),new(1,2,50),new(0,0),100){
            Sections=new(){
                ["antigravity"]=JsonSerializer.SerializeToElement(agStats,Protocol.Json),
                ["huge"]=JsonSerializer.SerializeToElement(new { pad = new string('x', 5000) },Protocol.Json)
            }
        };
        var trimmed=Connection.TrimSections(bigSample,4096,out var trimmedPayload);
        Check(trimmedPayload.Length<=4096 && trimmed is not null && trimmed.ContainsKey("antigravity") && !trimmed.ContainsKey("huge"),"TrimSections drops largest extension section first to keep frame within limit");

        string fakeToken=new('a',64);
        string derived=AgentStatusServer.AccessKey(fakeToken);
        string localUrl=AgentStatusServer.BuildLocalUrl("192.0.2.10",fakeToken);
        Check(Protocol.IsLowerHex(derived,16)&&!derived.Contains(fakeToken)&&localUrl.Length<=64,"AgentStatusServer derives a compact 16-hex key and <=64 byte URL");
        using var server=new AgentStatusServer(()=>fakeToken,()=>agStats,()=>gemStats,()=>true,()=>false,port:0);
        server.Start();
        using var cts=new CancellationTokenSource(TimeSpan.FromSeconds(5));
        var serverTask=Task.Run(()=>server.RunAsync(cts.Token));
        using var http=new HttpClient(new HttpClientHandler{UseProxy=false}){Timeout=TimeSpan.FromSeconds(3)};
        var denied=http.GetAsync($"http://127.0.0.1:{server.BoundPort}/a?k=0000000000000000",cts.Token).GetAwaiter().GetResult();
        var allowed=http.GetAsync($"http://127.0.0.1:{server.BoundPort}/a?k={derived}",cts.Token).GetAwaiter().GetResult();
        var body=allowed.Content.ReadAsStringAsync(cts.Token).GetAwaiter().GetResult();
        Check(denied.StatusCode==System.Net.HttpStatusCode.Forbidden&&allowed.StatusCode==System.Net.HttpStatusCode.OK&&body.Contains("\"ag\"")&&body.Contains("\"gm\""),"AgentStatusServer rejects invalid keys and serves sanitized JSON on valid key");
        cts.Cancel();server.Dispose();
        try{serverTask.GetAwaiter().GetResult();}catch(OperationCanceledException){}

        Check(Protocol.ParseControl(System.Text.Encoding.UTF8.GetBytes("{\"type\":\"buddy.control\",\"v\":1,\"id\":1,\"action\":\"focus\",\"value\":12}")) is { Action: "focus", Value: 12 },"Protocol accepts focus command for Antigravity (12)");
        Check(Protocol.ParseControl(System.Text.Encoding.UTF8.GetBytes("{\"type\":\"buddy.control\",\"v\":1,\"id\":2,\"action\":\"focus\",\"value\":13}")) is { Action: "focus", Value: 13 },"Protocol accepts focus command for Gemini (13)");
        Check(DisplayGlyphs.Covers("中文测试，你好！Antigravity · Gemini"),"DisplayGlyphs covers GB2312 Simplified Chinese and punctuation");
        Check(DisplayGlyphs.Covers("概览 活跃会话 最近动态 进行中 已记录 等待确认"),"DisplayGlyphs covers new Overview/Tasks Chinese strings");

        var prioritySample=new PcStats("pc.stats",1,1,"PC",123,new(10,null,"CPU"),new(10,null,100,8000,"GPU"),new(1,2,50),new(0,0),100){
            Sections=new(){
                ["antigravity"]=JsonSerializer.SerializeToElement(new { pad = new string('a', 900) },Protocol.Json),
                ["gemini"]=JsonSerializer.SerializeToElement(new { pad = new string('g', 200) },Protocol.Json)
            }
        };
        int agOnlyLimit=JsonSerializer.SerializeToUtf8Bytes(prioritySample with { Sections=new(){ ["antigravity"]=prioritySample.Sections!["antigravity"] } },Protocol.Json).Length;
        var priorityTrimmed=Connection.TrimSections(prioritySample,agOnlyLimit,out var priorityPayload);
        Check(priorityPayload.Length<=agOnlyLimit && priorityTrimmed is not null && priorityTrimmed.ContainsKey("antigravity") && !priorityTrimmed.ContainsKey("gemini"),"TrimSections protects antigravity over smaller secondary sections");

        Check(DisplayApps.Antigravity.ShownOffline && DisplayApps.Gemini.ShownOffline,"Antigravity and Gemini are shown offline like Codex");
        var resNames=typeof(DisplayApps).Assembly.GetManifestResourceNames();
        Check(DisplayApps.Antigravity.Logo=="AntigravityLogo.png" && resNames.Any(n=>n.EndsWith("AntigravityLogo.png")),"Antigravity logo resource is embedded");
        Check(DisplayApps.Gemini.Logo=="GeminiLogo.png" && resNames.Any(n=>n.EndsWith("GeminiLogo.png")),"Gemini logo resource is embedded");
        Check(DisplayGlyphs.Covers("终端 登录 安装 账户限额 剩余 重置 预计用完"),"DisplayGlyphs covers new Antigravity usage Chinese strings");

        const string agySample = """
        {"conversation_id":"","status":"SUCCESS","command":{"name":"usage","data":{"groups":[
          {"name":"Claude and GPT models","buckets":[
            {"id":"3p-weekly","window":"weekly","remaining_fraction":0.990268,"reset_time":"2026-12-28T08:25:31Z"},
            {"id":"3p-5h","window":"5h","remaining_fraction":0.980536,"reset_time":"2026-12-21T13:25:31Z"}]},
          {"name":"Gemini Models","buckets":[
            {"id":"gemini-weekly","window":"weekly","remaining_fraction":0.850221,"reset_time":"2026-12-28T06:33:07Z"},
            {"id":"gemini-5h","window":"5h","remaining_fraction":0.068639,"reset_time":"2026-12-21T09:26:30Z"}]}
        ]}}}
        """;
        using (var agyDoc = JsonDocument.Parse(agySample))
        {
            var parsedUsage = ExternalAgentContract.ParseAntigravityUsage(agyDoc.RootElement, TimeZoneInfo.Utc);
            Check(parsedUsage.Available && parsedUsage.Status=="live" && parsedUsage.Groups.Count==2 &&
                  parsedUsage.Groups[0].Name=="Gemini Models" &&
                  parsedUsage.Groups[0].Primary.WindowMinutes==300 &&
                  Math.Abs(parsedUsage.Groups[0].Primary.RemainingPercent - 6.9) < 0.01 &&
                  parsedUsage.Groups[0].Primary.ResetsAt == DateTimeOffset.Parse("2026-12-21T09:26:30Z").ToUnixTimeSeconds() &&
                  parsedUsage.Groups[0].Secondary.WindowMinutes==10080 &&
                  Math.Abs(parsedUsage.Groups[0].Secondary.RemainingPercent - 85.0) < 0.01 &&
                  parsedUsage.Groups[1].Name=="Claude and GPT models",
                  "ParseAntigravityUsage puts Gemini first with 5h primary and weekly secondary");
        }
        using (var emptyAgy = JsonDocument.Parse("{}"))
        {
            var emptyUsage = ExternalAgentContract.ParseAntigravityUsage(emptyAgy.RootElement);
            Check(!emptyUsage.Available && emptyUsage.Status=="no_limits" && emptyUsage.Groups.Count==0,
                  "ParseAntigravityUsage safely handles empty payload");
        }

        Check(DisplayGlyphs.Covers("ありがとう カタカナ ♪ 嘅咗係唔喺嘢啲咁佢哋睇冇 愛恋夢涙桜"),
              "DisplayGlyphs covers Japanese Kana, Cantonese chars, and key lyrics Kanji");
        string tradFitted = DisplayGlyphs.FitLineForDisplay("連續劇 我們的愛 富士山下 關於愛情 沒有那麼難");
        Check(DisplayGlyphs.Covers(tradFitted) && tradFitted.Contains("连续剧") && (tradFitted.Contains("爱情") || tradFitted.Contains("愛情")),
              "FitLineForDisplay maps Traditional Chinese lyrics into covered glyphs");
        string rareFitted = DisplayGlyphs.FitLineForDisplay("风吹过那片䶮田野");
        Check(DisplayGlyphs.Covers(rareFitted) && rareFitted.Contains('·') && rareFitted.Contains("田野"),
              "FitLineForDisplay replaces isolated rare glyph with dot instead of dropping readable line");
        var jpEntry = new LyricsCache.Entry("k-jp", now, true, false, "[00:01.00]ありがとう 夢の続き\n[00:05.00]愛しているよ\n[00:10.00]君と歩いた道", null, 180);
        var jpBuilt = LyricsService.Build("k-jp", jpEntry, DisplayGlyphs.Covers, DisplayGlyphs.FitLineForDisplay);
        Check(jpBuilt.State == LyricsState.Synced && jpBuilt.Document is not null && jpBuilt.Document.Lines.All(l => l.Text is not null),
              "LyricsService.Build renders Japanese synced lyrics without Unsupported error");
        var koEntry = new LyricsCache.Entry("k-ko", now, true, false, "[00:01.00]안녕하세요 사랑해요\n[00:05.00]보고 싶어요", null, 180);
        var koBuilt = LyricsService.Build("k-ko", koEntry, DisplayGlyphs.Covers, DisplayGlyphs.FitLineForDisplay);
        Check(koBuilt.State == LyricsState.Unsupported,
              "LyricsService.Build still flags genuinely unsupported Hangul lyrics as Unsupported");

        var vt = new VirtualTimeline();
        var t0 = DateTimeOffset.Parse("2026-12-21T09:00:00Z");
        var (m0, a0) = vt.Advance("song-a", true, 1.0, t0, 200_000);
        Check(m0 == 0 && a0 == t0, "VirtualTimeline starts at 0 on new track");
        var (m1, a1) = vt.Advance("song-a", false, 1.0, t0.AddSeconds(42), 200_000);
        Check(m1 == 42_000 && a1 == t0.AddSeconds(42), "VirtualTimeline freezes elapsed position on pause");
        var (m2, a2) = vt.Advance("song-a", true, 1.0, t0.AddSeconds(60), 200_000);
        Check(m2 == 42_000 && a2 == t0.AddSeconds(60), "VirtualTimeline resumes from frozen position");
        var (m3, _) = vt.Advance("song-a", false, 1.0, t0.AddSeconds(400), 200_000);
        Check(m3 == 200_000, "VirtualTimeline clamps position to track duration");
        var (m4, _) = vt.Advance("song-b", true, 1.0, t0.AddSeconds(410), 150_000);
        Check(m4 == 0, "VirtualTimeline resets to 0 when track changes");

        // Expanded artist glyph coverage & Traditional -> Simplified search normalization
        Check(DisplayGlyphs.Covers("陈奕迅 陶喆 林宥嘉 谢霆锋 汪苏泷 许嵩 田馥甄 袁娅维 窦唯 范玮琪 杨丞琳 鹿晗"),
              "DisplayGlyphs covers expanded common artist name characters");
        Check(MusicContract.SourceName("cloudmusic.exe") == "网易云音乐",
              "MusicContract.SourceName maps cloudmusic.exe to NetEase Cloud Music Chinese display name");
        Check(DisplayGlyphs.ToSimplifiedText("薛之謙") == "薛之谦" && DisplayGlyphs.ToSimplifiedText("愛錯") == "爱错",
              "ToSimplifiedText converts Traditional characters even when natively covered");
        Check(LrclibClient.CleanSearchTitle("Rainy Blue～1997 Track～") == "Rainy Blue" &&
              LrclibClient.CleanSearchTitle("前前前世 (movie ver.)") == "前前前世",
              "CleanSearchTitle strips edition markers and trailing parenthetical suffixes");

        // LRCLIB fallback: Traditional artist -> Simplified artist
        var lrclibHandler = new MediaFixFakeHandler(req =>
        {
            string q = Uri.UnescapeDataString(req.RequestUri!.PathAndQuery);
            if (q.Contains("api/search") && q.Contains("artist_name=薛之谦"))
                return (System.Net.HttpStatusCode.OK, "[{\"id\":3693917,\"trackName\":\"演员\",\"artistName\":\"薛之谦\",\"duration\":261,\"instrumental\":false,\"syncedLyrics\":\"[00:01.00]简单点\"}]");
            return (System.Net.HttpStatusCode.NotFound, "");
        });
        var lrclibFallback = new LrclibClient(lrclibHandler).FindAsync("演员", "薛之謙", "初学者", 261, CancellationToken.None).GetAwaiter().GetResult();
        Check(lrclibFallback.Outcome == LrclibOutcome.Found && lrclibFallback.Record?.Id == 3693917,
              "LrclibClient falls back from Traditional artist to Simplified artist");

        // NetEaseLyricsClient: direct ID, search+fetch, and instrumental detection
        var ncmHandler = new MediaFixFakeHandler(req =>
        {
            string q = Uri.UnescapeDataString(req.RequestUri!.PathAndQuery);
            if (q.Contains("api/song/lyric?id=409040"))
                return (System.Net.HttpStatusCode.OK, "{\"code\":200,\"lrc\":{\"lyric\":\"[00:00.00]作词 : 大木誠\\n[00:26.43]人影も見えない 午前0時\"}}");
            if (q.Contains("api/song/lyric?id=999"))
                return (System.Net.HttpStatusCode.OK, "{\"code\":200,\"nolyric\":true}");
            if (q.Contains("api/search/get/web"))
                return (System.Net.HttpStatusCode.OK, "{\"code\":200,\"result\":{\"songs\":[{\"id\":409040,\"name\":\"Rainy Blue\",\"duration\":261000,\"artists\":[{\"name\":\"德永英明\"}]}]}}");
            return (System.Net.HttpStatusCode.NotFound, "");
        });
        var ncmClient = new NetEaseLyricsClient(ncmHandler);
        var ncmDirect = ncmClient.FetchByIdAsync(409040, 261, CancellationToken.None).GetAwaiter().GetResult();
        Check(ncmDirect.Outcome == LrclibOutcome.Found && ncmDirect.Record?.SyncedLyrics?.Contains("午前0時") == true,
              "NetEaseLyricsClient fetches synced LRC by exact song ID");
        var ncmSearch = ncmClient.FindAsync("Rainy Blue～1997 Track～", "德永英明", 261, 0, CancellationToken.None).GetAwaiter().GetResult();
        Check(ncmSearch.Outcome == LrclibOutcome.Found && ncmSearch.Record?.Id == 409040,
              "NetEaseLyricsClient searches with cleaned title and fetches synced LRC");
        var ncmInst = ncmClient.FetchByIdAsync(999, 180, CancellationToken.None).GetAwaiter().GetResult();
        Check(ncmInst.Outcome == LrclibOutcome.Found && ncmInst.Record?.Instrumental == true,
              "NetEaseLyricsClient detects nolyric instrumental tracks");

        // LyricsCache versioning: old v0 miss expires immediately while Found=true stays valid
        string tmpCacheDir = Path.Combine(Path.GetTempPath(), "clawpal-lyrics-ver-test-" + Guid.NewGuid().ToString("N"));
        try
        {
            var verCache = new LyricsCache(tmpCacheDir);
            verCache.Put(new LyricsCache.Entry("old-miss", now, false, false, null, null, Version: 0));
            verCache.Put(new LyricsCache.Entry("cur-miss", now, false, false, null, null, Version: LyricsCache.CurrentVersion));
            verCache.Put(new LyricsCache.Entry("old-hit", now, true, false, "[00:01.00]ok", null, Version: 0));
            Check(verCache.Get("old-miss", now) is null, "LyricsCache invalidates older-version miss entries immediately");
            Check(verCache.Get("cur-miss", now) is not null, "LyricsCache keeps current-version miss entries within MissLifetime");
            Check(verCache.Get("old-hit", now) is not null, "LyricsCache preserves older-version hit entries");
        }
        finally { try { Directory.Delete(tmpCacheDir, true); } catch { } }

        // Feature 1: Context auto-switch contract & debounce
        var ctxCfg = new ContextSwitchConfig(true, 2, true, "antigravity", true, "audio", true, "monitor", true, "music");
        Check(ContextSwitchContract.Resolve("Antigravity", false, false, ctxCfg) == "antigravity", "ContextSwitch maps Antigravity to antigravity");
        Check(ContextSwitchContract.Resolve("wemeetapp", false, true, ctxCfg) == "audio", "ContextSwitch prioritizes meeting over music");
        Check(ContextSwitchContract.Resolve("explorer", true, false, ctxCfg) == "monitor", "ContextSwitch maps active game to monitor");
        Check(ContextSwitchContract.Resolve("Spotify", false, true, ctxCfg) == "music", "ContextSwitch maps Spotify to music");
        var ctxTracker = new ContextSwitchTracker();
        var s0 = ctxTracker.Sample("Code", false, false, ctxCfg, 0);
        var s1 = ctxTracker.Sample("Code", false, false, ctxCfg, 1500);
        var s2 = ctxTracker.Sample("Code", false, false, ctxCfg, 2200);
        Check(s0.Seq == 0 && s1.Seq == 0 && s2.Seq == 1 && s2.App == "antigravity", "ContextSwitchTracker debounces transitions");

        // Auto-return Home wire field serialization
        var ahOff = new PcStats("pc.stats", 1, 1, "PC", 123, new(10, null, "CPU"), new(10, null, 100, 8000, "GPU"), new(1, 2, 50), new(0, 0), 100);
        var ahOn = ahOff with { AutoHomeSeconds = 90 };
        using (var docOff = JsonDocument.Parse(JsonSerializer.Serialize(ahOff, Protocol.Json)))
        using (var docOn = JsonDocument.Parse(JsonSerializer.Serialize(ahOn, Protocol.Json)))
        {
            Check(!docOff.RootElement.TryGetProperty("auto_home_seconds", out _) &&
                  docOn.RootElement.GetProperty("auto_home_seconds").GetInt32() == 90,
                  "PcStats serializes auto_home_seconds when set and omits when null");
        }

        // Feature 2: Bilingual lyrics alignment, 3-element JSON, and per-track offset
        var origLines = LyricsContract.ParseLrc("[00:01.00]Hello world\n[00:05.00]Good night");
        var transLines = LyricsContract.ParseLrc("[00:01.15]你好世界\n[00:05.20]晚安");
        var aligned = LyricsContract.AlignTranslations(origLines, transLines);
        var (bilingDoc, bilingState) = LyricsContract.ForDisplay("k-bi", LyricsKind.Synced, aligned, DisplayGlyphs.Covers, DisplayGlyphs.FitLineForDisplay);
        string bilingJson = bilingDoc is null ? "" : System.Text.Encoding.UTF8.GetString(LyricsContract.DisplayJson(bilingDoc));
        Check(bilingState == LyricsState.Synced && bilingJson.Contains("你好世界") && bilingJson.Contains("[1000,\"Hello world\",\"你好世界\"]"),
              "LyricsContract emits 3-element bilingual lyrics JSON");
        Check(LyricsService.NeedsChineseTranslation("[00:01.00]Hello world this is an English song with lots of lyrics here"),
              "NeedsChineseTranslation detects non-Chinese lyrics for translation enrichment");
        Check(!LyricsService.NeedsChineseTranslation("[00:01.00]简单点说话的方式简单点你又不是个演员"),
              "NeedsChineseTranslation skips already-Chinese lyrics");

        // Feature 3: Standby photo JPEG encoder
        using (var srcBmp = new Bitmap(1200, 900))
        using (var g = Graphics.FromImage(srcBmp))
        {
            g.Clear(Color.SteelBlue);
            g.FillRectangle(Brushes.Orange, 100, 100, 500, 400);
            byte[]? jpg = StandbyPhotos.EncodeCoverJpeg(srcBmp, 800, 440, StandbyPhotos.MaxBytes);
            Check(jpg is not null && jpg.Length > 100 && jpg.Length <= StandbyPhotos.MaxBytes && jpg[0] == 0xFF && jpg[1] == 0xD8,
                  "StandbyPhotos.EncodeCoverJpeg produces valid bounded baseline JPEG");
        }

        // Feature 4 & protocol: all 4 new control actions parse cleanly
        Check(Protocol.ParseControl(System.Text.Encoding.UTF8.GetBytes("{\"type\":\"buddy.control\",\"v\":1,\"id\":1,\"action\":\"lyrics_offset\",\"value\":5500}")) is { Action: "lyrics_offset", Value: 5500 },
              "Protocol parses lyrics_offset control");
        Check(Protocol.ParseControl(System.Text.Encoding.UTF8.GetBytes("{\"type\":\"buddy.control\",\"v\":1,\"id\":2,\"action\":\"lyrics_bilingual\",\"value\":1}")) is { Action: "lyrics_bilingual", Value: 1 },
              "Protocol parses lyrics_bilingual control");
        Check(Protocol.ParseControl(System.Text.Encoding.UTF8.GetBytes("{\"type\":\"buddy.control\",\"v\":1,\"id\":3,\"action\":\"standby_next\"}")) is { Action: "standby_next" },
              "Protocol parses standby_next control");
        Check(Protocol.ParseControl(System.Text.Encoding.UTF8.GetBytes("{\"type\":\"buddy.control\",\"v\":1,\"id\":4,\"action\":\"pet_rested\"}")) is { Action: "pet_rested" },
              "Protocol parses pet_rested control");
        Check(Protocol.ParseControl(System.Text.Encoding.UTF8.GetBytes("{\"type\":\"buddy.control\",\"v\":1,\"id\":5,\"action\":\"lyrics_offset\",\"value\":10001}")) is null,
              "Protocol rejects out-of-range lyrics_offset");

        // Scheme A NetEase SMTC helpers (InfLink-rs NCM-{ID} genre & AUMID)
        Check(MusicContract.ParseNetEaseGenreSongId(["Pop", "NCM-409040"]) == 409040 &&
              MusicContract.ParseNetEaseGenreSongId(["Rock"]) == 0 &&
              MusicContract.IsNetEaseSession("InfLink.SMTC", ["NCM-12345"]) &&
              MusicContract.SourceName("InfLink.SMTC", ["NCM-12345"]) == "网易云音乐" &&
              MusicContract.ProcessName("InfLink.SMTC", ["NCM-12345"]) == "cloudmusic",
              "MusicContract recognizes InfLink-rs NetEase SMTC sessions and NCM song IDs");

        Check(DisplayGlyphs.Covers("紫外线 气压 能见度 北风 东北 东风 东南 南风 西南 西风 西北 很强 极强 网易云音乐 全屏歌词 封面分屏 来杯热饮歇歇小钳子 慢下来喝口水状态更好 开黑中钳子已锁定手柄 这波操作稳如老蟹 性能拉满有点烫爪 火力全开风扇转起来啦 星光守夜早点休息哦 夜深了小蟹陪你安静值班"),
              "DisplayGlyphs covers new Weather, Music, and Mascot Chinese UI strings");

        return count;
    }

    private sealed class MediaFixFakeHandler(Func<HttpRequestMessage, (System.Net.HttpStatusCode Status, string Body)> respond) : HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
        {
            var (status, body) = respond(request);
            return Task.FromResult(new HttpResponseMessage(status)
            {
                Content = new StringContent(body, System.Text.Encoding.UTF8, "application/json")
            });
        }
    }
}
