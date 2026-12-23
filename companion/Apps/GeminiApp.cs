namespace ClawPal.Companion;

/* Gemini: Gemini CLI lifecycle hooks plus Google Gemini Desktop detection (GeminiMonitor.cs). */
internal sealed class GeminiApp : DisplayApp
{
    public override string Key => "gemini";
    public override string Name => L.Text("gemini");
    public override string Description => L.Text("gemini_description");
    public override string Mascot => "typing";
    public override bool ShownOffline => true;
    public override bool OpensByItself => true;
    internal override string? Logo => "GeminiLogo.png";
    internal override string PreviewTitle => "gemini";
    internal override string PreviewNote(DeviceSettings settings) => L.DisplayText(settings.Language, "gemini_description");

    internal override void DrawIcon(Graphics g, RectangleF r, Pen pen, Color ink)
    {
        float cx = r.X + r.Width * .5f, cy = r.Y + r.Height * .5f;
        float rx = r.Width * .38f, ry = r.Height * .38f;
        float ix = r.Width * .10f, iy = r.Height * .10f;
        PointF[] star =
        [
            new(cx, cy - ry), new(cx + ix, cy - iy),
            new(cx + rx, cy), new(cx + ix, cy + iy),
            new(cx, cy + ry), new(cx - ix, cy + iy),
            new(cx - rx, cy), new(cx - ix, cy - iy)
        ];
        g.DrawPolygon(pen, star);
    }

    internal override object? Telemetry(Configuration config) => GeminiMonitor.Current?.Snapshot;

    internal override void Options(AppOptions o)
    {
        o.Add(AppOptions.Caption(L.Text("gemini_link_title")), 4);
        o.Add(AppOptions.Note(L.Text("gemini_link_description")));
        var link = new ClawButton { Text = L.Text("gemini_link_button") };
        var unlink = new ClawButton { Text = L.Text("gemini_link_disconnect") };
        var focus = new ClawButton { Text = L.Text("gemini_focus_button") };
        o.Add(AppOptions.Row(520, (link, 0), (unlink, 0), (focus, 0)));
        string StatusText()
        {
            if (o.Preview) return L.Text("gemini_link_ready");
            string cli = GeminiBridge.Status;
            bool desktop = GeminiMonitor.IsDesktopRunning();
            return desktop ? $"{cli} · {L.Text("gemini_desktop_running")}" : cli;
        }
        var status = o.Add(AppOptions.Note(StatusText()), 16);
        link.Click += (_, _) =>
        {
            try { if (!o.Preview) GeminiBridge.Install(); status.Text = StatusText(); o.Moment("happy"); }
            catch (Exception error) { status.Text = error.Message; o.Moment("error"); }
        };
        unlink.Click += (_, _) =>
        {
            try { if (!o.Preview) GeminiBridge.Uninstall(); status.Text = L.Text("gemini_link_removed"); o.Moment(null); }
            catch (Exception error) { status.Text = error.Message; o.Moment("error"); }
        };
        focus.Click += (_, _) => { if (!o.Preview) WindowFocus.FocusGemini(); };
    }
}
