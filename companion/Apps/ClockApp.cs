namespace ClawPal.Companion;

/* Clock: a quieter view of the time, with the day's weather under it. */
internal sealed class ClockApp : DisplayApp
{
    internal override string PreviewNote(DeviceSettings settings) => L.DisplayText(settings.Language, "local_time");
    public override string Key => "clock";
    public override int? LegacyId => 1;
    public override string Name => L.Text("clock");
    public override string Description => L.Text("local_time_with_an_optional_little_forecast");
    public override string Mascot => "sleeping";
    public override bool ShownOffline => true;
    internal override void DrawIcon(Graphics g, RectangleF r, Pen pen, Color ink) => Face(g, r, pen);
    /* A clock face with its hands; the Timer adds a crown. */
    internal static void Face(Graphics g, RectangleF r, Pen pen)
    {
        float x = r.X, y = r.Y, w = r.Width, h = r.Height;
        g.DrawEllipse(pen, x + w * .16f, y + h * .16f, w * .68f, h * .68f); g.DrawLine(pen, x + w * .5f, y + h * .5f, x + w * .5f, y + h * .3f); g.DrawLine(pen, x + w * .5f, y + h * .5f, x + w * .68f, y + h * .6f);
    }
    internal override void Options(AppOptions o)
    {
        o.PageButton(L.Text("clock_weather_settings"), SettingsForm.SettingsPage.Clock, 260);
        string mode = o.Value("clock.standby_mode", o.Config.StandbyMode);
        var modeBox = new ChoiceBox { Size = new Size(220, 40) };
        string[] modeKeys = ["classic", "art", "photo"];
        modeBox.Items.AddRange([L.Text("standby_mode_classic"), L.Text("standby_mode_art"), L.Text("standby_mode_photo")]);
        modeBox.SelectedIndex = Math.Max(0, Array.IndexOf(modeKeys, mode));
        modeBox.SelectedIndexChanged += (_, _) => o.Change("clock.standby_mode", modeKeys[Math.Max(0, modeBox.SelectedIndex)], (c, v) => c.StandbyMode = v);
        o.Add(AppOptions.Column(AppOptions.Caption(L.Text("standby_mode_label")), modeBox), 10);

        string folder = o.Value("clock.photo_folder", o.Config.PhotoFolder);
        var folderNote = AppOptions.Note(string.IsNullOrWhiteSpace(folder) ? L.Text("standby_folder_none") : folder);
        var pickBtn = new ClawButton { Text = L.Text("standby_choose_folder") };
        var clearBtn = new ClawButton { Text = L.Text("standby_clear_folder") };
        pickBtn.Click += (_, _) =>
        {
            using var dialog = new FolderBrowserDialog();
            if (Directory.Exists(folder)) dialog.SelectedPath = folder;
            if (dialog.ShowDialog() == DialogResult.OK)
            {
                folder = dialog.SelectedPath;
                folderNote.Text = folder;
                o.Change("clock.photo_folder", folder, (c, v) => c.PhotoFolder = v);
            }
        };
        clearBtn.Click += (_, _) =>
        {
            folder = "";
            folderNote.Text = L.Text("standby_folder_none");
            o.Change("clock.photo_folder", "", (c, v) => c.PhotoFolder = v);
        };
        o.Add(AppOptions.Column(AppOptions.Caption(L.Text("standby_photo_folder")), AppOptions.Row(520, (pickBtn, 0), (clearBtn, 0)), folderNote), 10);

        int[] intervals = [30, 60, 300];
        int curInt = o.Value("clock.photo_interval", o.Config.PhotoIntervalSeconds);
        var intBox = new ChoiceBox { Size = new Size(220, 40) };
        intBox.Items.AddRange([L.Text("standby_interval_30s"), L.Text("standby_interval_60s"), L.Text("standby_interval_300s")]);
        int selIdx = Array.IndexOf(intervals, curInt);
        intBox.SelectedIndex = selIdx >= 0 ? selIdx : 1;
        intBox.SelectedIndexChanged += (_, _) => o.Change("clock.photo_interval", intervals[Math.Max(0, intBox.SelectedIndex)], (c, v) => c.PhotoIntervalSeconds = v);
        o.Add(AppOptions.Column(AppOptions.Caption(L.Text("standby_interval_label")), intBox));
    }
}
