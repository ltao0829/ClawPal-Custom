namespace ClawPal.Companion;

/* Antigravity: read-only local conversation metadata and running state (AntigravityMonitor.cs). */
internal sealed class AntigravityApp : DisplayApp
{
    public override string Key => "antigravity";
    public override string Name => L.Text("antigravity");
    public override string Description => L.Text("antigravity_description");
    public override string Mascot => "typing";
    public override bool ShownOffline => true;
    public override bool OpensByItself => true;
    internal override string? Logo => "AntigravityLogo.png";
    internal override string PreviewTitle => "antigravity";
    internal override string PreviewNote(DeviceSettings settings) => L.DisplayText(settings.Language, "antigravity_description");

    internal override void DrawIcon(Graphics g, RectangleF r, Pen pen, Color ink)
    {
        float x = r.X, y = r.Y, w = r.Width, h = r.Height;
        // Upward A-arch motif representing lift / antigravity.
        g.DrawLine(pen, x + w * .22f, y + h * .82f, x + w * .50f, y + h * .18f);
        g.DrawLine(pen, x + w * .50f, y + h * .18f, x + w * .78f, y + h * .82f);
        g.DrawArc(pen, x + w * .24f, y + h * .52f, w * .52f, h * .28f, 200, 140);
    }

    internal override object? Telemetry(Configuration config)
    {
        var stats = AntigravityMonitor.Current?.Snapshot;
        if (stats is null) return null;
        var usage = AntigravityUsage.Current?.Snapshot;
        return usage is not null ? stats with { Usage = usage } : stats;
    }

    internal override void Options(AppOptions o)
    {
        o.Add(AppOptions.Caption(L.Text("antigravity_status_title")), 4);
        o.Add(AppOptions.Note(L.Text("antigravity_status_note")));
        string StatusText()
        {
            if (o.Preview) return L.Text("antigravity_status_ready", 1, 3);
            var stats = (AntigravityMonitor.Current ?? new AntigravityMonitor()).Refresh();
            if (!stats.Running && !stats.Available) return L.Text("antigravity_status_closed");
            return L.Text("antigravity_status_ready", stats.WorkingCount, stats.TotalCount);
        }
        var status = o.Add(AppOptions.Note(StatusText()), 4);
        string UsageText()
        {
            if (o.Preview) return L.Text("antigravity_usage_note", "Gemini Models: 5h 7% · Weekly 85%");
            var u = AntigravityUsage.Current?.Snapshot;
            if (u is null || !u.Available || u.Groups.Count == 0)
                return L.Text("antigravity_usage_note", u?.Status ?? "waiting");
            var g = u.Groups[0];
            string p = g.Primary.Available ? $"{g.Primary.RemainingPercent:0.#}%" : "--";
            string s = g.Secondary.Available ? $" · {g.Secondary.RemainingPercent:0.#}%" : "";
            return L.Text("antigravity_usage_note", $"{g.Name}: {p}{s}");
        }
        var usageNote = o.Add(AppOptions.Note(UsageText()), 8);
        var refresh = new ClawButton { Text = L.Text("antigravity_refresh_button") };
        var focus = new ClawButton { Text = L.Text("antigravity_focus_button") };
        refresh.Click += (_, _) =>
        {
            try { AntigravityUsage.Current?.RequestRefresh(); status.Text = StatusText(); usageNote.Text = UsageText(); o.Moment("happy"); }
            catch (Exception error) { status.Text = error.Message; o.Moment("error"); }
        };
        focus.Click += (_, _) => { if (!o.Preview) WindowFocus.FocusAntigravity(); };
        o.Add(AppOptions.Row(520, (refresh, 0), (focus, 0)));
    }
}
