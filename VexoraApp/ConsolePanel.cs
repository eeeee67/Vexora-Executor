using System;
using System.Drawing;
using System.Windows.Forms;

namespace VexoraApp;

public class ConsolePanel : Panel
{
    private RichTextBox _output = null!;
    private Panel _toolbar = null!;
    private Button _btnClear = null!;
    private Button _btnCopy = null!;
    private Button _btnExport = null!;

    public ConsolePanel()
    {
        BackColor = Theme.Obsidian;
        Padding = new Padding(0);
        BuildUI();
    }

    private void BuildUI()
    {
        _toolbar = new Panel
        {
            Dock = DockStyle.Top,
            Height = 30,
            BackColor = Theme.Graphite,
        };

        var consoleLabel = new Label
        {
            Text = "Console / Output",
            Font = Theme.StatusFont,
            ForeColor = Theme.SoftSilver,
            AutoSize = false,
            Size = new Size(100, 20),
            Location = new Point(8, 5),
        };

        _btnClear = new Button
        {
            Text = "Clear",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.StatusFont,
            Size = new Size(60, 22),
            Location = new Point(Width - 224, 4),
            Cursor = Cursors.Hand,
        };
        _btnClear.Click += (_, _) => _output.Clear();

        _btnCopy = new Button
        {
            Text = "Copy",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.StatusFont,
            Size = new Size(60, 22),
            Location = new Point(Width - 156, 4),
            Cursor = Cursors.Hand,
        };
        _btnCopy.Click += (_, _) =>
        {
            if (_output.TextLength > 0)
                Clipboard.SetText(_output.Text);
        };

        _btnExport = new Button
        {
            Text = "Export Log",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.CyanAccent,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.StatusFont,
            Size = new Size(80, 22),
            Location = new Point(Width - 88, 4),
            Cursor = Cursors.Hand,
        };
        _btnExport.Click += (_, _) => ExportLog();

        _toolbar.Controls.Add(consoleLabel);
        _toolbar.Controls.Add(_btnClear);
        _toolbar.Controls.Add(_btnCopy);
        _toolbar.Controls.Add(_btnExport);

        _output = new RichTextBox
        {
            Dock = DockStyle.Fill,
            BackColor = Theme.Obsidian,
            ForeColor = Theme.SoftSilver,
            Font = Theme.ConsoleFont,
            BorderStyle = BorderStyle.None,
            ReadOnly = true,
            HideSelection = false,
        };

        Controls.Add(_output);
        Controls.Add(_toolbar);

        Resize += (_, _) =>
        {
            _btnClear.Location = new Point(Width - 224, 4);
            _btnCopy.Location = new Point(Width - 156, 4);
            _btnExport.Location = new Point(Width - 88, 4);
        };
    }

    public void Log(string message, Color? color = null)
    {
        if (_output.InvokeRequired)
        {
            _output.Invoke(new Action(() => Log(message, color)));
            return;
        }

        _output.SelectionStart = _output.TextLength;
        _output.SelectionLength = 0;
        _output.SelectionColor = color ?? Theme.SoftSilver;
        _output.AppendText($"[{DateTime.Now:HH:mm:ss}] {message}\n");
        _output.ScrollToCaret();
    }

    public void LogError(string message)
    {
        Log(message, Theme.ErrorRed);
    }

    public void LogSuccess(string message)
    {
        Log(message, Theme.SuccessGreen);
    }

    public void LogWarning(string message)
    {
        Log(message, Theme.WarningAmber);
    }

    public void LogInfo(string message)
    {
        Log(message, Theme.CyanAccent);
    }

    private void ExportLog()
    {
        using var dlg = new SaveFileDialog
        {
            Filter = "Text files (*.txt)|*.txt|All files (*.*)|*.*",
            Title = "Export Console Log",
            FileName = $"vexora-console-{DateTime.Now:yyyyMMdd-HHmmss}.txt",
        };
        if (dlg.ShowDialog() == DialogResult.OK)
        {
            try
            {
                System.IO.File.WriteAllText(dlg.FileName, _output.Text);
                LogSuccess($"[Console] Log exported: {dlg.FileName}");
            }
            catch (Exception ex)
            {
                LogError($"[Console] Failed to export: {ex.Message}");
            }
        }
    }
}
