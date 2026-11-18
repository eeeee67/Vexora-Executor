using System;
using System.Drawing;
using System.Windows.Forms;

namespace VexoraApp;

public class SettingsPanel : Panel
{
    public event Action? SettingsChanged;
    private readonly SettingsManager _settings;
    private NumericUpDown _fontSize = null!;
    private CheckBox _wordWrap = null!;
    private CheckBox _autoSave = null!;
    private Label _statusLabel = null!;

    public SettingsPanel(SettingsManager settings)
    {
        _settings = settings;
        BackColor = Theme.Graphite;
        Dock = DockStyle.Fill;
        AutoScroll = true;
        Padding = new Padding(20);
        BuildUI();
    }

    private void BuildUI()
    {
        var title = new Label
        {
            Text = "Settings",
            Font = Theme.TitleFont,
            ForeColor = Theme.ElectricViolet,
            AutoSize = false,
            Size = new Size(200, 32),
            Location = new Point(0, 0),
        };

        var fontLabel = new Label
        {
            Text = "Editor Font Size:",
            Font = Theme.NavFont,
            ForeColor = Theme.SoftSilver,
            AutoSize = false,
            Size = new Size(140, 24),
            Location = new Point(0, 50),
        };

        _fontSize = new NumericUpDown
        {
            Minimum = 8,
            Maximum = 24,
            Value = Math.Clamp(_settings.Settings.EditorFontSize, 8, 24),
            Size = new Size(60, 28),
            Location = new Point(150, 48),
            BackColor = Theme.SurfaceHover,
            ForeColor = Theme.SoftSilver,
        };

        var wrapLabel = new Label
        {
            Text = "Word Wrap:",
            Font = Theme.NavFont,
            ForeColor = Theme.SoftSilver,
            AutoSize = false,
            Size = new Size(100, 24),
            Location = new Point(0, 90),
        };

        _wordWrap = new CheckBox
        {
            Text = "Enabled",
            Font = Theme.NavFont,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.Graphite,
            Size = new Size(80, 24),
            Location = new Point(110, 88),
            Checked = _settings.Settings.WordWrap,
        };

        var autoLabel = new Label
        {
            Text = "Auto-save:",
            Font = Theme.NavFont,
            ForeColor = Theme.SoftSilver,
            AutoSize = false,
            Size = new Size(100, 24),
            Location = new Point(0, 120),
        };

        _autoSave = new CheckBox
        {
            Text = "Enabled",
            Font = Theme.NavFont,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.Graphite,
            Size = new Size(80, 24),
            Location = new Point(70, 118),
            Checked = _settings.Settings.AutoSave,
        };

        var libLabel = new Label
        {
            Text = "Script Library Location:",
            Font = Theme.NavFont,
            ForeColor = Theme.SoftSilver,
            AutoSize = false,
            Size = new Size(200, 24),
            Location = new Point(0, 160),
        };

        var libPath = new Label
        {
            Text = GetLibraryPath(),
            Font = Theme.StatusFont,
            ForeColor = Theme.MutedSilver,
            AutoSize = false,
            Size = new Size(400, 20),
            Location = new Point(0, 184),
        };

        var btnApply = new Button
        {
            Text = "Apply",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.ElectricViolet,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(80, 32),
            Location = new Point(0, 220),
            Cursor = Cursors.Hand,
        };
        btnApply.Click += (_, _) =>
        {
            _settings.Settings.EditorFontSize = (int)_fontSize.Value;
            _settings.Settings.WordWrap = _wordWrap.Checked;
            _settings.Settings.AutoSave = _autoSave.Checked;
            _settings.Save();
            SettingsChanged?.Invoke();
            _statusLabel.Text = "Settings saved.";
            _statusLabel.ForeColor = Theme.SuccessGreen;
        };

        var btnReset = new Button
        {
            Text = "Reset to Defaults",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(120, 32),
            Location = new Point(90, 220),
            Cursor = Cursors.Hand,
        };
        btnReset.Click += (_, _) =>
        {
            _settings.Settings = new AppSettings();
            _fontSize.Value = _settings.Settings.EditorFontSize;
            _wordWrap.Checked = _settings.Settings.WordWrap;
            _autoSave.Checked = _settings.Settings.AutoSave;
            _settings.Save();
            SettingsChanged?.Invoke();
            _statusLabel.Text = "Settings reset.";
            _statusLabel.ForeColor = Theme.SuccessGreen;
        };

        _statusLabel = new Label
        {
            Text = "Ready",
            Font = Theme.StatusFont,
            ForeColor = Theme.MutedSilver,
            AutoSize = false,
            Size = new Size(300, 20),
            Location = new Point(0, 260),
        };

        Controls.Add(title);
        Controls.Add(fontLabel);
        Controls.Add(_fontSize);
        Controls.Add(wrapLabel);
        Controls.Add(_wordWrap);
        Controls.Add(autoLabel);
        Controls.Add(_autoSave);
        Controls.Add(libLabel);
        Controls.Add(libPath);
        Controls.Add(btnApply);
        Controls.Add(btnReset);
        Controls.Add(_statusLabel);
    }

    private static string GetLibraryPath()
    {
        return Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
            "Vexora", "Scripts");
    }
}
