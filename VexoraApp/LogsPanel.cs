using System;
using System.Drawing;
using System.IO;
using System.Windows.Forms;

namespace VexoraApp;

public class LogsPanel : Panel
{
    private readonly ConsolePanel _console;
    private RichTextBox _logView = null!;
    private Label _statusLabel = null!;

    public LogsPanel(ConsolePanel console)
    {
        _console = console;
        BackColor = Theme.Graphite;
        Dock = DockStyle.Fill;
        Padding = new Padding(10);
        BuildUI();
    }

    private void BuildUI()
    {
        var title = new Label
        {
            Text = "Application Logs",
            Font = Theme.TitleFont,
            ForeColor = Theme.ElectricViolet,
            AutoSize = false,
            Size = new Size(200, 32),
            Location = new Point(0, 0),
        };

        var toolbar = new Panel
        {
            Dock = DockStyle.Top,
            Height = 40,
            BackColor = Theme.Obsidian,
        };

        var btnClear = new Button
        {
            Text = "Clear Logs",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(90, 28),
            Location = new Point(10, 6),
            Cursor = Cursors.Hand,
        };
        btnClear.Click += (_, _) => _console.ClearOutput();

        var btnExport = new Button
        {
            Text = "Export",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.CyanAccent,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(80, 28),
            Location = new Point(110, 6),
            Cursor = Cursors.Hand,
        };
        btnExport.Click += (_, _) => ExportLogs();

        toolbar.Controls.Add(btnClear);
        toolbar.Controls.Add(btnExport);

        _logView = new RichTextBox
        {
            Dock = DockStyle.Fill,
            BackColor = Theme.Obsidian,
            ForeColor = Theme.SoftSilver,
            Font = Theme.ConsoleFont,
            BorderStyle = BorderStyle.None,
            ReadOnly = true,
        };

        _statusLabel = new Label
        {
            Text = "Logs ready",
            Font = Theme.StatusFont,
            ForeColor = Theme.MutedSilver,
            AutoSize = false,
            Size = new Size(100, 20),
            Location = new Point(0, 0),
        };

        Controls.Add(_logView);
        Controls.Add(toolbar);
        Controls.Add(title);
        Controls.Add(_statusLabel);
        _console.OutputChanged += UpdateFromConsole;
        VisibleChanged += (_, _) => UpdateFromConsole();
        Disposed += (_, _) => _console.OutputChanged -= UpdateFromConsole;
    }

    private void UpdateFromConsole()
    {
        if (Visible) _logView.Text = _console.OutputText;
    }

    public void AddLogEntry(string message, string level = "INFO")
    {
        if (_logView.InvokeRequired)
        {
            _logView.Invoke(new Action(() => AddLogEntry(message, level)));
            return;
        }

        Color levelColor = level switch
        {
            "ERROR" => Theme.ErrorRed,
            "WARN" => Theme.WarningAmber,
            "SUCCESS" => Theme.SuccessGreen,
            _ => Theme.SoftSilver,
        };

        _logView.SelectionStart = _logView.TextLength;
        _logView.SelectionLength = 0;
        _logView.SelectionColor = levelColor;
        _logView.AppendText($"[{DateTime.Now:HH:mm:ss}] [{level}] {message}\n");
        _logView.ScrollToCaret();
    }

    private void ExportLogs()
    {
        using var dlg = new SaveFileDialog
        {
            Filter = "Text files (*.txt)|*.txt|All files (*.*)|*.*",
            Title = "Export Logs",
            FileName = $"vexora-logs-{DateTime.Now:yyyyMMdd-HHmmss}.txt",
        };
        if (dlg.ShowDialog() == DialogResult.OK)
        {
            try
            {
                File.WriteAllText(dlg.FileName, _logView.Text);
                MessageBox.Show($"Logs exported to: {dlg.FileName}", "Vexora",
                    MessageBoxButtons.OK, MessageBoxIcon.Information);
            }
            catch (Exception ex)
            {
                MessageBox.Show($"Export failed: {ex.Message}", "Vexora",
                    MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
        }
    }
}
