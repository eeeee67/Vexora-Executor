using System.ComponentModel;
using System.Diagnostics;

namespace VexoraApp;

internal sealed class RobloxMonitorPanel : Panel
{
    private readonly Func<CancellationToken, IReadOnlyList<RobloxClient>> _scan;
    private readonly Func<RobloxClient, CancellationToken, RobloxClientDetails> _inspect;
    private readonly Action<string> _copyText;
    private readonly Action<string> _openFolder;
    private readonly Action<string> _showDetails;
    private readonly System.Windows.Forms.Timer _timer = new() { Interval = 2500 };
    private readonly CancellationTokenSource _stop = new();
    private readonly Label _status = new() { Text = "● Checking…", AutoSize = true, ForeColor = Theme.WarningAmber };
    private readonly CheckBox _auto = new() { Text = "Auto Detection", AutoSize = true, Checked = true, ForeColor = Theme.SoftSilver };
    private readonly ListView _clients = new()
    {
        View = View.Details, FullRowSelect = true, MultiSelect = false, HideSelection = false,
        Dock = DockStyle.Fill, BackColor = Theme.Obsidian, ForeColor = Theme.SoftSilver,
        AccessibleName = "Running Roblox clients",
    };
    private readonly Button _refresh = ActionButton("Refresh Processes");
    private readonly Button _copy = ActionButton("Copy PID");
    private readonly Button _details = ActionButton("View Process Details");
    private readonly Button _location = ActionButton("Open Executable Location");
    private readonly Label _feedback = new() { Dock = DockStyle.Bottom, Height = 22, ForeColor = Theme.MutedSilver, AutoEllipsis = true };

    private bool _inspecting;
    internal Task? RefreshWork { get; private set; }

    public RobloxMonitorPanel(Func<CancellationToken, IReadOnlyList<RobloxClient>>? scan = null,
        Func<RobloxClient, CancellationToken, RobloxClientDetails>? inspect = null,
        Action<string>? copyText = null, Action<string>? openFolder = null, Action<string>? showDetails = null)
    {
        _scan = scan ?? RobloxProcessReader.Scan;
        _inspect = inspect ?? RobloxProcessReader.Inspect;
        _copyText = copyText ?? Clipboard.SetText;
        _openFolder = openFolder ?? OpenFolder;
        _showDetails = showDetails ?? (message => MessageBox.Show(this, message, "Roblox process details",
            MessageBoxButtons.OK, MessageBoxIcon.Information));
        BackColor = Theme.Graphite;
        Padding = new Padding(8);
        Size = new Size(630, 187);
        var header = new FlowLayoutPanel { Dock = DockStyle.Top, Height = 28, WrapContents = false };
        header.Controls.Add(_status);
        header.Controls.Add(_auto);
        var actions = new TableLayoutPanel { Dock = DockStyle.Bottom, Height = 34, ColumnCount = 4, RowCount = 1 };
        foreach (int width in new[] { 25, 14, 28, 33 })
            actions.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, width));
        actions.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        actions.Controls.Add(_refresh, 0, 0);
        actions.Controls.Add(_copy, 1, 0);
        actions.Controls.Add(_details, 2, 0);
        actions.Controls.Add(_location, 3, 0);
        _clients.Columns.Add("Process", 176);
        _clients.Columns.Add("PID", 76);
        _clients.Columns.Add("Started (local)", 190);
        Controls.Add(_clients);
        Controls.Add(_feedback);
        Controls.Add(actions);
        Controls.Add(header);

        _timer.Tick += (_, _) => RequestRefresh();
        _auto.CheckedChanged += (_, _) => UpdateMonitoring();
        VisibleChanged += (_, _) => UpdateMonitoring();
        _refresh.Click += (_, _) => RequestRefresh();
        _copy.Click += (_, _) => CopyPid();
        _details.Click += async (_, _) => await InspectSelected(false);
        _location.Click += async (_, _) => await InspectSelected(true);
        _clients.SelectedIndexChanged += (_, _) => UpdateActions();
        UpdateActions();
    }

    protected override void OnHandleCreated(EventArgs e)
    {
        base.OnHandleCreated(e);
        UpdateMonitoring();
    }

    private void UpdateMonitoring()
    {
        if (IsDisposed || Disposing || !IsHandleCreated) return;
        _timer.Enabled = Visible && _auto.Checked;
        if (_timer.Enabled || (Visible && RefreshWork == null)) RequestRefresh();
    }

    private void RequestRefresh()
    {
        if (IsDisposed || Disposing || RefreshWork is { IsCompleted: false }) return;
        RefreshWork = RefreshAsync(_stop.Token);
    }

    private async Task RefreshAsync(CancellationToken token)
    {
        _refresh.Enabled = false;
        _status.Text = "● Checking…";
        _status.ForeColor = Theme.WarningAmber;
        try
        {
            var clients = await Task.Run(() => _scan(token), token);
            if (token.IsCancellationRequested || IsDisposed) return;
            var selected = SelectedClient;
            _clients.BeginUpdate();
            try
            {
                _clients.Items.Clear();
                foreach (var client in clients)
                {
                    var row = new ListViewItem([client.Name, client.Pid.ToString(),
                        client.Started?.ToString("g") ?? "Unavailable"]) { Tag = client };
                    _clients.Items.Add(row);
                    if (client == selected) row.Selected = true;
                }
            }
            finally { _clients.EndUpdate(); }
            _status.Text = clients.Count == 0 ? "● Roblox Not Running (0)" : $"● Roblox Running ({clients.Count})";
            _status.ForeColor = clients.Count == 0 ? Theme.ErrorRed : Theme.SuccessGreen;
        }
        catch (OperationCanceledException) when (token.IsCancellationRequested) { }
        catch (Exception error) when (error is Win32Exception or UnauthorizedAccessException or InvalidOperationException)
        {
            if (token.IsCancellationRequested || IsDisposed) return;
            _clients.Items.Clear();
            _status.Text = "● Roblox status unavailable";
            _status.ForeColor = Theme.WarningAmber;
            _feedback.Text = "Process refresh failed. Try Refresh Processes again.";
        }
        finally
        {
            if (!token.IsCancellationRequested && !IsDisposed)
            {
                _refresh.Enabled = true;
                UpdateActions();
            }
        }
    }

    private RobloxClient? SelectedClient => _clients.SelectedItems.Count == 1
        ? _clients.SelectedItems[0].Tag as RobloxClient : null;

    private void UpdateActions()
    {
        bool selected = SelectedClient != null;
        _copy.Enabled = selected;
        _details.Enabled = selected && !_inspecting;
        _location.Enabled = selected && !_inspecting;
    }

    private void CopyPid()
    {
        if (SelectedClient is not { } client) return;
        try
        {
            _copyText(client.Pid.ToString());
            _feedback.Text = $"Copied PID {client.Pid}.";
        }
        catch (System.Runtime.InteropServices.ExternalException)
        {
            _feedback.Text = "Clipboard unavailable. Try again.";
        }
    }

    private async Task InspectSelected(bool openFolder)
    {
        if (SelectedClient is not { } client || _inspecting) return;
        _inspecting = true;
        UpdateActions();
        var token = _stop.Token;
        try
        {
            var details = await Task.Run(() => _inspect(client, token), token);
            if (token.IsCancellationRequested || IsDisposed) return;
            if (!openFolder)
            {
                string started = details.Client.Started?.ToString("F") ?? "Unavailable";
                _showDetails($"{client.Name}\nPID: {client.Pid}\nStarted: {started}\nExecutable: {details.Path ?? "Unavailable"}\n{details.Note}");
                return;
            }
            if (details.Path == null || Path.GetDirectoryName(details.Path) is not { } folder || !Directory.Exists(folder))
            {
                _feedback.Text = details.Note ?? "Executable folder unavailable.";
                return;
            }
            _openFolder(folder);
            _feedback.Text = "Opened executable folder.";
        }
        catch (OperationCanceledException) when (token.IsCancellationRequested) { }
        catch (Exception error) when (error is Win32Exception or IOException or UnauthorizedAccessException or InvalidOperationException)
        {
            if (!token.IsCancellationRequested && !IsDisposed) _feedback.Text = "Could not access executable details or open the folder.";
        }
        finally
        {
            _inspecting = false;
            if (!token.IsCancellationRequested && !IsDisposed) UpdateActions();
        }
    }

    private static void OpenFolder(string folder)
    {
        using var explorer = Process.Start(new ProcessStartInfo(folder) { UseShellExecute = true });
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing && !IsDisposed)
        {
            _timer.Dispose();
            _stop.Cancel();
            _stop.Dispose();
        }
        base.Dispose(disposing);
    }

    private static Button ActionButton(string text) => new()
    {
        Text = text, AccessibleName = text, Dock = DockStyle.Fill, AutoEllipsis = true, Font = Theme.StatusFont,
        FlatStyle = FlatStyle.Flat, BackColor = Theme.SurfaceHover, ForeColor = Theme.SoftSilver, Margin = new Padding(2)
    };
}
