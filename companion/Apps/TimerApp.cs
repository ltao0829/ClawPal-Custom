namespace ClawPal.Companion;

/* Timer: an adjustable countdown, kept entirely on the display. */
internal sealed class TimerApp : DisplayApp
{
    internal override string PreviewNote(DeviceSettings settings) => L.DisplayText(settings.Language, "a_countdown_for_anything");
    public override string Key => "timer";
    public override int? LegacyId => 3;
    public override string Name => L.Text("timer");
    public override string Description => L.Text("an_adjustable_countdown_for_anything");
    public override string Mascot => "thinking";
    public override bool ShownOffline => true;
    internal override void DrawIcon(Graphics g, RectangleF r, Pen pen, Color ink)
    {
        ClockApp.Face(g, r, pen);
        g.DrawLine(pen, r.X + r.Width * .4f, r.Y + r.Height * .05f, r.X + r.Width * .6f, r.Y + r.Height * .05f);
    }
    internal override void Options(AppOptions o)
    {
        int[] choices = [0, 30, 45, 60, 90];
        int cur = o.Value("timer.break_min", o.Config.BreakReminderMinutes);
        var box = new ChoiceBox { Size = new Size(220, 40) };
        box.Items.AddRange(choices.Select(m => m == 0 ? L.Text("break_reminder_off") : L.Text("break_reminder_min", m)).ToArray());
        int idx = Array.IndexOf(choices, cur);
        box.SelectedIndex = idx >= 0 ? idx : 3;
        box.SelectedIndexChanged += (_, _) => o.Change("timer.break_min", choices[Math.Max(0, box.SelectedIndex)], (c, v) => c.BreakReminderMinutes = v);
        o.Add(AppOptions.Column(AppOptions.Caption(L.Text("break_reminder_label")), box, AppOptions.Note(L.Text("break_reminder_note"))), 14);

        bool ctxOn = o.Value("ctx.enabled", o.Config.ContextSwitchEnabled);
        var dev = AppOptions.Switch(L.Text("context_dev"), o.Value("ctx.dev", o.Config.ContextDevEnabled), v => o.Change("ctx.dev", v, (c, val) => c.ContextDevEnabled = val));
        var mtg = AppOptions.Switch(L.Text("context_meeting"), o.Value("ctx.meeting", o.Config.ContextMeetingEnabled), v => o.Change("ctx.meeting", v, (c, val) => c.ContextMeetingEnabled = val));
        var gam = AppOptions.Switch(L.Text("context_game"), o.Value("ctx.game", o.Config.ContextGameEnabled), v => o.Change("ctx.game", v, (c, val) => c.ContextGameEnabled = val));
        var mus = AppOptions.Switch(L.Text("context_music"), o.Value("ctx.music", o.Config.ContextMusicEnabled), v => o.Change("ctx.music", v, (c, val) => c.ContextMusicEnabled = val));
        dev.Enabled = mtg.Enabled = gam.Enabled = mus.Enabled = ctxOn;
        o.Add(AppOptions.Switch(L.Text("context_switch_title"), ctxOn, v => { dev.Enabled = mtg.Enabled = gam.Enabled = mus.Enabled = v; o.Change("ctx.enabled", v, (c, val) => c.ContextSwitchEnabled = val); }), 2);
        o.Add(AppOptions.Note(L.Text("context_switch_note")), 8);
        o.Add(dev, 4); o.Add(mtg, 4); o.Add(gam, 4); o.Add(mus, 4);
    }
}
