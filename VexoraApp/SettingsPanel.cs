namespace VexoraApp;

public class SettingsPanel : Panel
{
    private readonly SettingsManager _settings;
    public event Action? SettingsChanged;
    public event Action? LayoutReset;
    public event Action? LibraryLocationChanged;

    public SettingsPanel(SettingsManager settings)
    {
        _settings = settings;
        AutoScroll = true;
        BackColor = Theme.Graphite;
        var form = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, WrapContents = false,
            FlowDirection = FlowDirection.TopDown, Padding = new Padding(16), ForeColor = Theme.SoftSilver };
        var size = new NumericUpDown { Minimum = 8, Maximum = 24, Width = 84, Value = Math.Clamp(settings.Settings.EditorFontSize, 8, 24) };
        var font = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Width = 235 };
        font.Items.AddRange(System.Drawing.FontFamily.Families.Select(f => f.Name).Cast<object>().ToArray());
        font.SelectedItem = settings.Settings.EditorFontFamily;
        if (font.SelectedIndex < 0) font.SelectedItem = "Consolas";
        var wrap = new CheckBox { Text = "Wrap editor lines", AutoSize = true, Checked = settings.Settings.WordWrap };
        var gutter = new CheckBox { Text = "Show line numbers", AutoSize = true, Checked = settings.Settings.ShowLineNumbers };
        var checkpoint = new NumericUpDown { Minimum = 1, Maximum = 30, Width = 84,
            Value = Math.Clamp(settings.Settings.DraftIntervalSeconds, 1, 30) };
        var retention = new NumericUpDown { Minimum = 100, Maximum = 2000, Increment = 100, Width = 84,
            Value = Math.Clamp(settings.Settings.RetainedOutputMessages, 100, 2000) };
        var follow = new CheckBox { Text = "Follow new output", AutoSize = true, Checked = settings.Settings.FollowOutput };
        var autosave = new CheckBox { Text = "Autosave unchanged files", AutoSize = true, Checked = settings.Settings.AutoSave };
        var light = new CheckBox { Text = "Light editor", AutoSize = true, Checked = settings.Settings.LightEditor };
        var cyan = new CheckBox { Text = "Cyan primary action", AutoSize = true, Checked = settings.Settings.CyanActions };
        var timestamps = new CheckBox { Text = "Timestamp new output", AutoSize = true, Checked = settings.Settings.OutputTimestamps };
        var runWithF6 = new CheckBox { Text = "Use F6 to run (instead of F5)", AutoSize = true, Checked = settings.Settings.RunWithF6 };
        var timeout = new NumericUpDown { Minimum = 4, Maximum = 8, Width = 84,
            Value = Math.Clamp(settings.Settings.ExecutionTimeoutSeconds, 4, 8) };
        var status = new Label { AutoSize = true };
        var choose = ButtonFor("Choose library folder");
        choose.Click += (_, _) =>
        {
            using var dialog = new FolderBrowserDialog { Description = "Choose the root of the script library" };
            if (dialog.ShowDialog(this) != DialogResult.OK) return;
            _settings.Settings.ScriptLibraryLocation = dialog.SelectedPath;
            bool saved = _settings.Save();
            status.Text = saved ? "Library folder set." : "Library folder changed for this session only.";
            LibraryLocationChanged?.Invoke();
        };
        var save = ButtonFor("Apply preferences");
        save.Click += (_, _) =>
        {
            settings.Settings.EditorFontSize = (int)size.Value;
            settings.Settings.EditorFontFamily = font.SelectedItem as string ?? "Consolas";
            settings.Settings.WordWrap = wrap.Checked;
            settings.Settings.ShowLineNumbers = gutter.Checked;
            settings.Settings.DraftIntervalSeconds = (int)checkpoint.Value;
            settings.Settings.RetainedOutputMessages = (int)retention.Value;
            settings.Settings.FollowOutput = follow.Checked;
            settings.Settings.AutoSave = autosave.Checked;
            settings.Settings.LightEditor = light.Checked;
            settings.Settings.CyanActions = cyan.Checked;
            settings.Settings.OutputTimestamps = timestamps.Checked;
            settings.Settings.RunWithF6 = runWithF6.Checked;
            settings.Settings.ExecutionTimeoutSeconds = (int)timeout.Value;
            status.Text = settings.Save() ? "Preferences saved." : "Could not save preferences to disk.";
            SettingsChanged?.Invoke();
        };
        var reset = ButtonFor("Reset layout");
        reset.Click += (_, _) => { LayoutReset?.Invoke(); status.Text = "Layout reset."; };
        form.Controls.AddRange([new Label { Text = "Editor font", AutoSize = true }, font,
            new Label { Text = "Font size", AutoSize = true }, size, wrap, gutter, autosave,
            new Label { Text = "Draft checkpoint interval (seconds)", AutoSize = true }, checkpoint, light, cyan, timestamps,
            follow, new Label { Text = "Maximum retained output messages", AutoSize = true }, retention,
            runWithF6, new Label { Text = "Host request timeout (seconds)", AutoSize = true }, timeout,
            choose, save, reset, status]);
        Controls.Add(form);
    }

    private static Button ButtonFor(string text) => new()
    {
        Text = text, AutoSize = true, FlatStyle = FlatStyle.Flat, ForeColor = Theme.SoftSilver,
        BackColor = Theme.SurfaceHover, FlatAppearance = { BorderSize = 0 },
    };
}
