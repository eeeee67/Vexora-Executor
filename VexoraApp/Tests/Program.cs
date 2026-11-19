using VexoraApp;
using System.Diagnostics;

internal static class Program
{
    [STAThread]
    private static void Main(string[] args)
    {
        Application.SetHighDpiMode(HighDpiMode.PerMonitorV2);
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        if (args is ["--roblox-monitor"])
        {
            RobloxMonitorTests();
            return;
        }
        if (args is ["--roblox-monitor", var monitorScreenshot])
        {
            RobloxMonitorTests();
            using var monitorScratch = new ScratchDirectory();
            using var dashboard = new MainWindow(monitorScratch.Path) { ClientSize = new Size(1450, 1000) };
            dashboard.Show();
            var panel = Descendants(dashboard).OfType<RobloxMonitorPanel>().Single();
            PumpUntil(() => panel.RefreshWork?.IsCompleted == true);
            var monitorButtons = Descendants(panel).OfType<Button>().ToArray();
            Check(monitorButtons.Length == 4 && monitorButtons.All(button => button.Visible &&
                button.Parent!.ClientRectangle.Contains(button.Bounds)), "production dashboard process controls fit their toolbar");
            Capture(dashboard, monitorScreenshot);
            return;
        }
        if (args is ["--draft-child", var recoveryPath])
        {
            using var console = new ConsolePanel();
            using var childEditor = new ExecutorPanel(console, recoveryPath);
            using var childWindow = new Form { Opacity = 0, ShowInTaskbar = false };
            childWindow.Controls.Add(childEditor);
            childWindow.Show();
            Application.DoEvents();
            Descendants(childEditor).OfType<RichTextBox>().Single().Text = "print('recovered after forced exit')";
            PumpUntil(() => File.Exists(Path.Combine(recoveryPath, "editor-drafts.json")));
            Console.WriteLine("draft ready");
            Thread.Sleep(Timeout.Infinite);
            return;
        }
        RuntimeTests().GetAwaiter().GetResult();
        StabilityTests().GetAwaiter().GetResult();
        RobloxMonitorTests();
        using var scratch = new ScratchDirectory();
        using var window = new MainWindow(scratch.Path);
        window.Show();
        Application.DoEvents();
        SynchronizationContext.SetSynchronizationContext(new WindowsFormsSynchronizationContext());
        var controls = Descendants(window).ToArray();
        var executor = controls.OfType<ExecutorPanel>().Single();
        Check(controls.OfType<Label>().Any(label => label.Visible && label.Text.Contains("Application memory")),
            "dashboard displays actual process metrics");
        var health = controls.OfType<Button>().Single(button => button.Text == "Check runtime health");
        Click(health);
        var sharedConsole = controls.OfType<ConsolePanel>().Single();
        PumpUntil(() => sharedConsole.OutputText.Contains("Runtime health check passed (42)."));
        Check(health.Enabled, "dashboard health checks the standalone host");
        sharedConsole.LogError("overdrive-filter-error");
        sharedConsole.LogInfo("overdrive-filter-info");
        Descendants(sharedConsole).OfType<ComboBox>().Single().SelectedItem = "Error";
        Check(sharedConsole.OutputText.Contains("overdrive-filter-error") &&
            !sharedConsole.OutputText.Contains("overdrive-filter-info"), "console severity filter");
        Descendants(sharedConsole).OfType<ComboBox>().Single().SelectedIndex = 0;
        var filter = Descendants(sharedConsole).OfType<TextBox>().Single();
        filter.Text = "overdrive-filter-info";
        Check(sharedConsole.OutputText.Contains("overdrive-filter-info") &&
            !sharedConsole.OutputText.Contains("overdrive-filter-error"), "console text search");
        filter.Clear();
        if (args.Length > 0) Capture(window, Path.Combine(Path.GetDirectoryName(args[0])!, "Dashboard.png"));
        var sidebar = controls.OfType<Button>().Where(button => button.Tag is string).ToArray();
        Check(sidebar.Length == 10, "ten navigation buttons");
        foreach (var button in sidebar)
        {
            button.PerformClick();
            Application.DoEvents();
            Check(button.BackColor == Theme.ElectricViolet, $"navigate to {button.Tag}");
        }
        sidebar.Single(button => (string?)button.Tag == "Executor").PerformClick();
        Check(executor.Visible, "returned to editor");
        Check(executor.Width > 500 && executor.Height > 250, "editor layout");
        window.Size = new Size(1800, 1000);
        Application.DoEvents();
        var tabs = Descendants(executor).OfType<TabControl>().Single();
        var path = Path.Combine(scratch.Path, "smoke-test.luau");
        File.WriteAllText(path, "local message: string = 'editor smoke test'\nprint(message)");
        Check(executor.LoadScript(path), "load script from disk");
        var editor = tabs.SelectedTab!.Controls.OfType<RichTextBox>().Single();
        string originalScript = editor.Text;
        editor.Select(editor.TextLength, 0);
        editor.SelectedText = "\n-- undo smoke";
        Click(Descendants(executor).OfType<Button>().Single(button => button.Text == "Undo"));
        Check(editor.Text == originalScript, "Undo restores script text");
        Click(Descendants(executor).OfType<Button>().Single(button => button.Text == "Redo"));
        Check(editor.Text.EndsWith("-- undo smoke"), "Redo restores edit");
        ExerciseEditorDialogs(executor, editor);
        editor.AppendText("\n-- updated");
        Check(executor.SaveAll() && File.ReadAllText(path).EndsWith("-- updated"), "save all writes a modified document");
        Check(tabs.TabCount == 2, "loaded file in a second tab");

        var output = Descendants(window).OfType<ConsolePanel>().SelectMany(Descendants).OfType<RichTextBox>().Single();
        var buttons = Toolbar(executor);
        Check(buttons.Select(b => b.Text).SequenceEqual(["Inject", "Execute", "Stop", "Clear", "Open", "Save"]),
            "required toolbar order");
        var inject = buttons[0];
        var execute = buttons[1];
        var stop = buttons[2];
        var status = Descendants(executor).OfType<Label>().Single(label => label.Text.StartsWith("● "));
        string Connection() => status.Text;
        Check(!execute.Enabled && !stop.Enabled && Connection() == "● Disconnected", "disconnected controls");
        bool connectingDisabled = false;
        status.TextChanged += (_, _) =>
        {
            if (Connection() == "● Connecting") connectingDisabled = !execute.Enabled && !stop.Enabled;
        };
        Click(inject);
        PumpUntil(() => execute.Enabled);
        Check(connectingDisabled, "connecting controls");
        Check(Connection() == "● Connected" && output.Text.Contains("Runtime DLL loaded."),
            "Inject establishes a real runtime connection");
        Click(execute);
        PumpUntil(() => output.Text.Contains("Execution completed."));
        Check(output.Text.Contains("editor smoke test"), "Execute streams real output to the console");
        var validate = Descendants(executor).OfType<Button>().Single(button => button.Text == "Validate");
        editor.Text = "print('validation must not execute')";
        Click(validate);
        PumpUntil(() => output.Text.Contains("Validation passed."));
        Check(!output.Text.Contains("validation must not execute"), "native validation does not execute script");
        editor.Text = "-- malformed next line\nlocal =";
        Click(validate);
        PumpUntil(() => executor.LastOperation.StartsWith("Validation failed"));
        Check(executor.NavigateToLastError() && editor.GetLineFromCharIndex(editor.SelectionStart) == 1,
            "native diagnostic navigates to the rejected line");
        var restart = Descendants(executor).OfType<Button>().Single(button => button.Text == "Restart Host");
        string beforeRestart = executor.HostDetails.Split('\n')[0];
        Click(restart);
        PumpUntil(() => Connection() == "● Connected" && executor.HostDetails.Split('\n')[0] != beforeRestart);
        Check(executor.HostDetails.Contains("VexoraRuntime.dll"), "host restart creates a new PID and loads the runtime");
        var diagnostics = Descendants(window).OfType<Button>().Single(button => button.AccessibleName == "Show or hide diagnostics");
        Click(diagnostics);
        Check(Descendants(window).OfType<TextBox>().Any(box => box.Visible && box.Text.Contains("LAST OPERATION")),
            "diagnostics pane renders host and last-operation data");
        if (args.Length > 0)
            Capture(window, args[0]);
        Click(diagnostics);
        editor.Text = "print('ui stop test')\nwhile true do end";
        Click(execute);
        PumpUntil(() => output.Text.Contains("ui stop test"));
        Click(stop);
        PumpUntil(() => Connection() is "● Disconnected" or "● Error" || output.Text.Contains("time limit exceeded"));
        if (Connection() != "● Disconnected") Console.WriteLine(output.Text);
        Check(!execute.Enabled, "Stop disconnects and disables Execute");
        Check(inject.Enabled, "Inject is enabled after Stop");
        Click(inject);
        PumpUntil(() => execute.Enabled || Connection() == "● Error");
        if (Connection() != "● Connected") Console.WriteLine(output.Text);
        Check(Connection() == "● Connected", "Inject reconnects after Stop");
        ConnectionErrorTest(scratch.Path);
        RecoveryTests();
        LibraryPreferencesTest(scratch.Path);
        if (args.Length > 0)
            LayoutMatrix(Path.GetDirectoryName(args[0])!, scratch.Path);
    }

    private static void RobloxMonitorTests()
    {
        var beta = new RobloxClient(120, "RobloxPlayerBeta.exe", DateTime.Now);
        var legacy = new RobloxClient(121, "RobloxPlayer.exe", null);
        IReadOnlyList<RobloxClient> snapshot = [];
        bool hold = false;
        using var started = new ManualResetEventSlim();
        using var cancelled = new ManualResetEventSlim();
        int scans = 0;
        string? copied = null, opened = null, shown = null;
        string executable = Path.Combine(Path.GetTempPath(), "fixture.exe");
        using var window = new Form { ClientSize = new Size(650, 220), ShowInTaskbar = false };
        using var monitor = new RobloxMonitorPanel(token =>
        {
            Interlocked.Increment(ref scans);
            if (!Volatile.Read(ref hold)) return Volatile.Read(ref snapshot);
            started.Set();
            token.WaitHandle.WaitOne();
            cancelled.Set();
            token.ThrowIfCancellationRequested();
            return [];
        }, (client, _) => client.Pid == beta.Pid
            ? new(client, executable, null)
            : new(client, null, "Windows did not allow access to executable details."),
            copyText: text => copied = text, openFolder: folder => opened = folder, showDetails: message => shown = message);
        window.Controls.Add(monitor);
        window.Show();
        Application.DoEvents();
        var rows = Descendants(monitor).OfType<ListView>().Single();
        var status = Descendants(monitor).OfType<Label>().First(label => label.Text.StartsWith("●"));
        var auto = Descendants(monitor).OfType<CheckBox>().Single();
        var refresh = Descendants(monitor).OfType<Button>().Single(button => button.Text == "Refresh Processes");

        PumpUntil(() => status.Text.Contains("Not Running (0)"));
        Check(rows.Items.Count == 0, "Roblox closed snapshot renders Not Running");
        Volatile.Write(ref snapshot, [beta, legacy]);
        Click(refresh);
        PumpUntil(() => rows.Items.Count == 2);
        Check(status.Text.Contains("Running (2)") && rows.Items[1].SubItems[2].Text == "Unavailable",
            "both client names appear separately; inaccessible start time remains optional");
        rows.Items[0].Selected = true;
        Button Action(string label) => Descendants(monitor).OfType<Button>().Single(button => button.Text == label);
        Click(Action("Copy PID"));
        Check(copied == "120", "Copy PID sends only the selected process ID");
        Click(Action("View Process Details"));
        PumpUntil(() => shown != null);
        Check(shown!.Contains("PID: 120") && shown.Contains(executable), "details show the selected PID and accessible executable path");
        Click(Action("Open Executable Location"));
        PumpUntil(() => opened != null);
        Check(opened == Path.GetDirectoryName(executable), "location control requests the executable's folder");
        rows.Items[0].Selected = false;
        rows.Items[1].Selected = true;
        Click(Descendants(monitor).OfType<Button>().Single(button => button.Text == "Open Executable Location"));
        PumpUntil(() => Descendants(monitor).OfType<Label>().Any(label => label.Text.Contains("Windows did not allow")));
        Check(rows.Items.Count == 2, "denied executable inspection shows an error without clearing clients");

        Volatile.Write(ref snapshot, []);
        PumpUntil(() => status.Text.Contains("Not Running (0)"));
        Check(rows.Items.Count == 0, "automatic polling detects exit");
        auto.Checked = false;
        PumpUntil(() => monitor.RefreshWork?.IsCompleted == true);
        int previous = Volatile.Read(ref scans);
        var wait = Stopwatch.StartNew();
        while (wait.ElapsedMilliseconds < 2700) { Application.DoEvents(); Thread.Sleep(15); }
        Check(Volatile.Read(ref scans) == previous, "disabling auto detection stops polling");
        Volatile.Write(ref hold, true);
        Click(refresh);
        PumpUntil(() => started.IsSet);
        var work = monitor.RefreshWork!;
        Check(status.Text.Contains("Checking") && !refresh.Enabled, "manual refresh remains available with auto detection off");
        window.Close();
        PumpUntil(() => cancelled.IsSet && work.IsCompleted);
        Check(monitor.IsDisposed, "closing the form cancels and completes the active monitor scan");

        var live = RobloxProcessReader.Scan(default);
        Console.WriteLine(live.Count == 0 ? "LIVE No Roblox client currently visible"
            : $"LIVE {string.Join(", ", live.Select(client => $"{client.Name} PID {client.Pid}"))}");
    }

    private static void ExerciseEditorDialogs(ExecutorPanel executor, RichTextBox editor)
    {
        void Interact(string command, string title, Action<Form> act)
        {
            using var timer = new System.Windows.Forms.Timer { Interval = 50 };
            Exception? failure = null;
            bool handled = false;
            timer.Tick += (_, _) =>
            {
                var dialog = Application.OpenForms.Cast<Form>().FirstOrDefault(form => form.Text == title);
                if (dialog == null) return;
                timer.Stop();
                handled = true;
                try { act(dialog); }
                catch (Exception error) { failure = error; }
                finally { if (!dialog.IsDisposed) dialog.Close(); }
            };
            timer.Start();
            Click(Descendants(executor).OfType<Button>().Single(button => button.Text == command));
            if (failure != null) throw new InvalidOperationException($"Dialog failed: {title}", failure);
            Check(handled, $"{title} dialog opens");
        }
        Interact("Find", "Find and replace", dialog =>
        {
            var fields = Descendants(dialog).OfType<TextBox>().ToArray();
            fields[0].Text = "undo smoke";
            fields[1].Text = "redo smoke";
            Descendants(dialog).OfType<Button>().Single(button => button.Text == "Find next").PerformClick();
            Check(editor.SelectedText == "undo smoke", "Find selects the matching text");
            Descendants(dialog).OfType<Button>().Single(button => button.Text == "Replace selection").PerformClick();
            Check(editor.Text.EndsWith("-- redo smoke"), "Replace updates the selected match");
        });
        Interact("Go to line", "Go to line", dialog =>
        {
            Descendants(dialog).OfType<TextBox>().Single().Text = "2";
            Descendants(dialog).OfType<Button>().Single(button => button.Text == "OK").PerformClick();
        });
        Check(editor.GetLineFromCharIndex(editor.SelectionStart) == 1, "Go to Line moves the caret");
    }

    private static void LibraryPreferencesTest(string scratch)
    {
        string settingsFile = Path.Combine(scratch, "preferences.json");
        string library = Directory.CreateDirectory(Path.Combine(scratch, "Library")).FullName;
        string favorite = Path.Combine(library, "first.luau");
        File.WriteAllText(favorite, "print('test')");
        File.WriteAllText(Path.Combine(library, "second.lua"), "-- other");
        var original = new SettingsManager(settingsFile);
        original.Settings.ScriptLibraryLocation = library;
        original.Settings.LibraryFavorites.Add(favorite);
        original.Settings.LibraryTags[favorite] = "smoke-tag";
        original.Settings.RecentDocuments.Add(favorite);
        original.Settings.RunWithF6 = true;
        original.Settings.ExecutionTimeoutSeconds = 5;
        original.Settings.LightEditor = true;
        original.Settings.OutputTimestamps = false;
        Check(original.Save(), "save IDE preferences to an isolated settings file");
        var loaded = new SettingsManager(settingsFile);
        loaded.Load();
        Check(loaded.Settings.RunWithF6 && loaded.Settings.LightEditor && !loaded.Settings.OutputTimestamps &&
            loaded.Settings.ExecutionTimeoutSeconds == 5 && loaded.Settings.RecentDocuments.SequenceEqual([favorite]),
            "editor, runtime, shortcut, output and recent preferences reload");
        using var panel = new LibraryPanel(loaded);
        var tree = Descendants(panel).OfType<TreeView>().Single();
        var search = Descendants(panel).OfType<TextBox>().Single();
        search.Text = "smoke-tag";
        var script = tree.Nodes[0].Nodes[0];
        Check(tree.Nodes.Count == 1 && tree.Nodes[0].Nodes.Count == 1 && script.Text.StartsWith("★") &&
            script.ToolTipText.Contains("bytes"), "scoped library loads tags, favorites and file metadata");
        search.Text = "";
        Descendants(panel).OfType<CheckBox>().Single().Checked = true;
        Check(tree.Nodes[0].Nodes.Count == 1, "favorites filter hides other scripts");
    }

    private static Button[] Toolbar(Control editor) => Descendants(editor).OfType<Button>().Where(button =>
        button.Text is "Inject" or "Execute" or "Stop" or "Clear" or "Open" or "Save").ToArray();

    private static void Click(Button button)
    {
        button.BeginInvoke(button.PerformClick);
        Application.DoEvents();
    }

    private static void LayoutMatrix(string directory, string scratch)
    {
        var display = Screen.PrimaryScreen!.Bounds;
        Console.WriteLine($"Windows display: {display.Width}x{display.Height}.");
        foreach (var dpi in new[] { 96, 120, 144 })
        foreach (var size in new[] { new Size(1280, 720), new Size(1920, 1080), new Size(2560, 1440), new Size(3440, 1440) })
        {
            using var window = new MainWindow(Path.Combine(scratch, "layout"));
            window.Show();
            Application.DoEvents();
            int actualDpi = window.DeviceDpi;
            if (actualDpi != dpi)
                window.Scale(new SizeF(dpi / (float)actualDpi, dpi / (float)actualDpi));
            window.ClientSize = size;
            Descendants(window).OfType<Button>().Single(button => (string?)button.Tag == "Executor").PerformClick();
            Application.DoEvents();
            var executor = Descendants(window).OfType<ExecutorPanel>().Single();
            var buttons = Toolbar(executor);
            Check(window.ClientSize == size && buttons.Length == 6 &&
                buttons.All(b => b.Visible && b.Parent!.ClientRectangle.Contains(b.Bounds)) &&
                buttons.Select(b => b.Top).Distinct().Count() == 1 &&
                buttons.Zip(buttons.Skip(1), (a, b) => a.Right <= b.Left).All(ok => ok),
                $"layout {size.Width}x{size.Height}, requested scale {dpi * 100 / 96}%, " +
                $"Windows DPI {actualDpi} ({(dpi == actualDpi ? "native DPI" : "scaled layout")})");
            var commands = Descendants(executor).OfType<Button>().Single(button => button.Text == "Commands");
            Check(commands.Visible && commands.Parent!.Controls.OfType<Button>().Where(button => button.Visible)
                .All(button => commands.Parent.ClientRectangle.Contains(button.Bounds)),
                $"document command overflow at {size.Width}x{size.Height}, scale {dpi * 100 / 96}%");
            Capture(window, Path.Combine(directory, $"Vexora-{size.Width}x{size.Height}-{dpi * 100 / 96}.png"));
        }
    }

    private static void Capture(Form window, string path)
    {
        using var screenshot = new Bitmap(window.ClientSize.Width, window.ClientSize.Height);
        window.DrawToBitmap(screenshot, window.ClientRectangle);
        screenshot.Save(path, System.Drawing.Imaging.ImageFormat.Png);
    }

    private static void PumpUntil(Func<bool> condition)
    {
        var timer = Stopwatch.StartNew();
        while (!condition() && timer.Elapsed < TimeSpan.FromSeconds(10))
        {
            Application.DoEvents();
            Thread.Sleep(15);
        }
        if (!condition()) throw new TimeoutException("Timed out waiting for a UI state.");
    }

    private static void ConnectionErrorTest(string scratch)
    {
        // Use a throwaway copy so the running and packaged installations stay intact.
        var broken = Directory.CreateDirectory(Path.Combine(scratch, "missing-runtime"));
        var hostName = "VexoraHost.exe";
        var host = Path.Combine(broken.FullName, hostName);
        File.Copy(Path.Combine(AppContext.BaseDirectory, "Native", hostName), host);
        try
        {
            HostConnection.OpenAsync(default, host).GetAwaiter().GetResult().DisposeAsync()
                .AsTask().GetAwaiter().GetResult();
            throw new Exception("Missing DLL unexpectedly connected.");
        }
        catch (IOException error)
        {
            Check(error.Message.Contains("Unable to load VexoraRuntime.dll"), "real connection failure with missing DLL");
        }
    }

    private static void RecoveryTests()
    {
        using var scratch = new ScratchDirectory();
        var childInfo = new ProcessStartInfo(Environment.ProcessPath!)
        {
            UseShellExecute = false, RedirectStandardOutput = true, CreateNoWindow = true,
        };
        if (Path.GetFileNameWithoutExtension(Environment.ProcessPath) == "dotnet")
            childInfo.ArgumentList.Add(typeof(Program).Assembly.Location);
        childInfo.ArgumentList.Add("--draft-child");
        childInfo.ArgumentList.Add(scratch.Path);
        using var child = Process.Start(childInfo)!;
        try
        {
            Check(child.StandardOutput.ReadLineAsync().WaitAsync(TimeSpan.FromSeconds(10)).GetAwaiter().GetResult()
                == "draft ready", "draft autosave reaches disk without closing");
        }
        finally
        {
            if (!child.HasExited) child.Kill();
            child.WaitForExit();
        }
        using var console = new ConsolePanel();
        using var editor = new ExecutorPanel(console, scratch.Path);
        var tabs = Descendants(editor).OfType<TabControl>().Single();
        Check(tabs.SelectedTab!.Text.EndsWith("•") &&
            Descendants(tabs).OfType<RichTextBox>().Single().Text.Contains("recovered after forced exit"),
            "recover unsaved editor text after an actual process kill");
        var path = Path.Combine(scratch.Path, "autosave.luau");
        File.WriteAllText(path, "local original = true");
        editor.ApplySettings(new AppSettings { AutoSave = true });
        Check(editor.LoadScript(path), "open an autosave target");
        var input = Descendants(tabs.SelectedTab!).OfType<RichTextBox>().Single();
        input.Text = "print('autosaved')";
        editor.FlushDrafts();
        Check(File.ReadAllText(path) == input.Text, "autosave updates an unchanged on-disk script");
        File.WriteAllText(path, "externally changed");
        input.Text = "local unsaved = true";
        editor.FlushDrafts();
        Check(File.ReadAllText(path) == "externally changed" &&
            File.ReadAllText(Path.Combine(scratch.Path, "editor-drafts.json")).Contains("local unsaved"),
            "external edit stays intact and pending edit becomes a recovery draft");
    }

    private static async Task StabilityTests()
    {
        var watch = Stopwatch.StartNew();
        string[] scripts = [
            "print(table.concat({'vex','ora'}))",
            "local n: number = 0 for i = 1, 100000 do n += i end assert(n > 0) print('vexora')",
            "local t = buffer.create(512) buffer.writeu8(t, 0, 42) assert(buffer.readu8(t, 0) == 42) print('vexora')",
            "local co = coroutine.create(function() return 'vexora' end) local ok, s = coroutine.resume(co) assert(ok) print(s)",
        ];
        for (int restart = 0; restart < 120; ++restart)
        {
            await using var connection = await HostConnection.OpenAsync(default);
            foreach (var script in scripts)
            {
                var output = new List<string>();
                var error = await connection.ExecuteAsync(script, output.Add, default);
                if (error != null || !output.SequenceEqual(["vexora"]))
                    throw new Exception($"Stability run {restart}: {error ?? string.Join(", ", output)}");
            }
            await Task.Delay(250);
        }
        Console.WriteLine($"PASS stability: 480 scripts over 120 fresh host sessions in {watch.Elapsed.TotalSeconds:F1}s");
    }

    private sealed class ScratchDirectory : IDisposable
    {
        public string Path { get; } = Directory.CreateTempSubdirectory("vexora-tests-").FullName;
        public void Dispose() => Directory.Delete(Path, recursive: true);
    }

    private static async Task RuntimeTests()
    {
        var output = new List<string>();
        string? error = await HostService.ExecuteScriptAsync("local n: number = 40\nprint(n + 2, 'ok')",
            output.Add, default);
        Check(error is null && output.SequenceEqual(["42\tok"]), "DLL, IPC, typed Luau, and console output");
        error = await HostService.ExecuteScriptAsync("local =", _ => { }, default);
        Check(error?.Contains("Script:1") == true, "compiler diagnostics");
        error = await HostService.ExecuteScriptAsync("error('expected')", _ => { }, default);
        Check(error?.Contains("expected") == true, "runtime diagnostics");
        error = await HostService.ExecuteScriptAsync("game:GetService('Players')", _ => { }, default);
        Check(error?.Contains("Roblox Studio") == true, "Roblox globals report incompatibility");
        error = await HostService.ExecuteScriptAsync("assert(os == nil and io == nil and debug == nil and loadstring == nil)",
            _ => { }, default);
        Check(error is null, "restricted libraries");
        error = await HostService.ExecuteScriptAsync("while true do end", _ => { }, default);
        Check(error?.Contains("time limit") == true, "Luau deadline");
        error = await HostService.ExecuteScriptAsync("print(string.rep('x', 70000))", _ => { }, default);
        Check(error?.Contains("output limit") == true, "Luau output budget");
        error = await HostService.ExecuteScriptAsync("local s = string.rep('x', 40 * 1024 * 1024)", _ => { }, default);
        Check(error?.Contains("memory", StringComparison.OrdinalIgnoreCase) == true, "Luau memory budget");
        using var cancellation = new CancellationTokenSource();
        try
        {
            await HostService.ExecuteScriptAsync("print('started')\nwhile true do end", _ => cancellation.Cancel(),
                cancellation.Token);
            throw new Exception("Cancellation was ignored.");
        }
        catch (OperationCanceledException) when (cancellation.IsCancellationRequested)
        {
            Console.WriteLine("PASS cancellation after native execution started");
        }
        error = await HostService.ExecuteScriptAsync("assert(true)", _ => { }, default);
        Check(error is null, "fresh host works after cancellation");
    }

    private static IEnumerable<Control> Descendants(Control control)
    {
        foreach (Control child in control.Controls)
        {
            yield return child;
            foreach (var descendant in Descendants(child))
                yield return descendant;
        }
    }

    private static void Check(bool condition, string test)
    {
        if (!condition) throw new Exception($"FAIL {test}");
        Console.WriteLine($"PASS {test}");
    }
}
