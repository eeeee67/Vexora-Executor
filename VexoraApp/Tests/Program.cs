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
        // UI tests use the standalone host connection as a deterministic
        // loopback seam. The default toolbar path injects VexoraRuntime.dll into
        // RobloxPlayerBeta.exe and connects to VexoraRoblox-<pid>.
        ExecutorPanel.ConnectionOverride = async token => await HostConnection.OpenAsync(token);
        RuntimeTests().GetAwaiter().GetResult();
        InjectorTests().GetAwaiter().GetResult();
        StabilityTests().GetAwaiter().GetResult();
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
        sidebar.Single(button => (string?)button.Tag == "Themes").PerformClick();
        Application.DoEvents();
        var themesPanel = Descendants(window).OfType<ThemesPanel>().Single();
        var applyTheme = Descendants(themesPanel).OfType<Button>().First(button => button.Text == "Apply");
        applyTheme.PerformClick();
        Application.DoEvents();
        Check(Theme.CurrentKey != "dark" &&
            sidebar.Single(button => (string?)button.Tag == "Themes").BackColor == Theme.ElectricViolet,
            "theme palette recolors the live workspace");
        Theme.ApplyPreset("dark");
        Application.DoEvents();
        Check(Theme.CurrentKey == "dark" && Theme.ElectricViolet == Color.FromArgb(138, 46, 255),
            "theme palette restores the default workspace colors");
        sidebar.Single(button => (string?)button.Tag == "Executor").PerformClick();
        Check(executor.Visible, "returned to editor");
        Check(executor.Width > 500 && executor.Height > 250, "editor layout");
        double testScale = window.DeviceDpi / 96.0;
        var screen = Screen.PrimaryScreen!.Bounds;
        window.Size = new Size(Math.Min((int)(1800 * testScale), screen.Width),
            Math.Min((int)(1000 * testScale), screen.Height));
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
        var diagnosticsReport = Descendants(window).OfType<TextBox>().FirstOrDefault(box => box.Visible && box.Text.Contains("LAST OPERATION"));
        Check(diagnosticsReport != null && diagnosticsReport.Text.Contains("PROCESS INJECTION") &&
            diagnosticsReport.Text.Contains("DEVICE"),
            "diagnostics pane renders host, runtime, injection and last-operation data");
        var injectDialogButton = Descendants(window).OfType<Button>().FirstOrDefault(button =>
            button.Visible && button.Text == "Inject DLL…");
        Check(injectDialogButton != null, "diagnostics exposes process injection");
        if (injectDialogButton != null)
        {
            bool dialogOpened = false;
            Exception? dialogFailure = null;
            using var dialogTimer = new System.Windows.Forms.Timer { Interval = 50 };
            dialogTimer.Tick += (_, _) =>
            {
                var dialog = Application.OpenForms.Cast<Form>().FirstOrDefault(form => form.Text == "Process injection");
                if (dialog == null) return;
                dialogTimer.Stop();
                dialogOpened = true;
                try
                {
                    var dialogCombos = Descendants(dialog).OfType<ComboBox>().ToArray();
                    var dllField = Descendants(dialog).OfType<TextBox>().FirstOrDefault(box => !box.ReadOnly);
                    var dialogInject = Descendants(dialog).OfType<Button>().FirstOrDefault(button => button.Text == "Inject");
                    Check(dialogCombos.Length == 2 && dialogCombos[0].Items.Count > 0,
                        "injection dialog lists live processes");
                    Check(dialogCombos[1].Items.Cast<object>().Any(item => item.ToString()!.Contains("Roblox", StringComparison.OrdinalIgnoreCase)),
                        "injection dialog exposes the Roblox vtable method");
                    Check(dllField != null && dllField.Text.EndsWith("VexoraRuntime.dll", StringComparison.OrdinalIgnoreCase),
                        "injection dialog defaults to the Vexora runtime DLL");
                    Check(dialogInject != null && dialog.AcceptButton == dialogInject,
                        "injection dialog has an inject action");
                    var robloxOnly = Descendants(dialog).OfType<CheckBox>().Single();
                    robloxOnly.Checked = true;
                    robloxOnly.Checked = false;
                    Check(dialogCombos[0].Items.Count > 0, "injection target filter refreshes");
                }
                catch (Exception error) { dialogFailure = error; }
                finally { dialog.Close(); }
            };
            dialogTimer.Start();
            Click(injectDialogButton);
            PumpUntil(() => dialogOpened);
            if (dialogFailure != null) throw new InvalidOperationException(dialogFailure.Message, dialogFailure);
            Check(dialogOpened, "process injection dialog opens");
        }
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
            var commandButton = Descendants(executor).OfType<Button>().Single(button => button.Text == command);
            Click(commandButton);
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
        string corruptFile = Path.Combine(scratch, "corrupt-settings.json");
        File.WriteAllText(corruptFile, "{ not valid json");
        var corrupt = new SettingsManager(corruptFile);
        corrupt.Load();
        Check(corrupt.LastError != null && File.Exists(corruptFile + ".corrupt") &&
            corrupt.Settings.EditorFontSize == 10, "corrupt settings are backed up and defaults restored");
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

    private static async Task InjectorTests()
    {
        string helper = Path.Combine(AppContext.BaseDirectory, "Native", "VexoraInjector.exe");
        string runtimeDll = Path.Combine(AppContext.BaseDirectory, "Native", "VexoraRuntime.dll");
        Check(File.Exists(helper), "native injector helper is deployed");
        Check(ProcessInjector.CheckDeployment() is null, "managed injector locates its helper");
        var targets = ProcessInjector.ListTargets();
        Check(targets.Any(target => target.Pid == Environment.ProcessId), "process enumeration includes the current process");

        var selftest = await RunHelperAsync(helper, ["--selftest", runtimeDll]);
        Check(selftest.ExitCode == 0 && selftest.Output.Contains("method=selftest"),
            "injector shellcode loads a DLL in-process without RWX pages");
        var robloxSelftest = await RunHelperAsync(helper, ["--selftest-roblox"]);
        Check(robloxSelftest.ExitCode == 0 && robloxSelftest.Output.Contains("method=roblox-selftest"),
            "Roblox CFG bitmap scan and shadow vtable dispatch self-test passes");

        foreach (var method in new[] { InjectionMethod.ThreadHijack, InjectionMethod.NtCreateThreadEx, InjectionMethod.CreateRemoteThread })
        {
            var info = new ProcessStartInfo(helper) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true };
            info.ArgumentList.Add("--hold");
            info.ArgumentList.Add("15000");
            using var child = Process.Start(info)!;
            try
            {
                await Task.Delay(150);
                var outcome = await ProcessInjector.InjectAsync(child.Id, runtimeDll, method, default, 5000);
                string expectedMethod = ProcessInjector.MethodArgument(method);
                Check(outcome.Success && outcome.Method == expectedMethod,
                    $"{expectedMethod} injection into a live child process");
                bool loaded = false;
                for (int attempt = 0; attempt < 20 && !loaded; ++attempt)
                {
                    child.Refresh();
                    if (child.HasExited) break;
                    loaded = child.Modules.Cast<ProcessModule>().Any(module =>
                        module.ModuleName.Equals("VexoraRuntime.dll", StringComparison.OrdinalIgnoreCase));
                    if (!loaded) await Task.Delay(50);
                }
                Check(loaded, $"injected DLL appears in the target module list ({expectedMethod})");
                Check(!child.HasExited, $"target survives {expectedMethod} injection");
                Check(ProcessInjector.LastReport.Contains("SUCCESS"), "injection result is recorded for diagnostics");
            }
            finally
            {
                if (!child.HasExited) { child.Kill(); child.WaitForExit(); }
            }
        }
    }

    private static async Task<(int ExitCode, string Output)> RunHelperAsync(string helper, string[] arguments)
    {
        var info = new ProcessStartInfo(helper)
        {
            UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true,
            StandardOutputEncoding = System.Text.Encoding.UTF8, StandardErrorEncoding = System.Text.Encoding.UTF8,
        };
        foreach (string argument in arguments) info.ArgumentList.Add(argument);
        using var process = Process.Start(info)!;
        string output = await process.StandardOutput.ReadToEndAsync();
        string error = await process.StandardError.ReadToEndAsync();
        await process.WaitForExitAsync();
        return (process.ExitCode, output + error);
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
        var helperOutput = new List<string>();
        error = await HostService.ExecuteScriptAsync(
            "local env = getgenv()\nenv.answer = 42\nassert(getgenv().answer == 42)\nwarn('notice')\nprint('done')",
            helperOutput.Add, default);
        Check(error is null && helperOutput.SequenceEqual(["notice", "done"]),
            "warn output and getgenv table");
        error = await HostService.ExecuteScriptAsync("local function inner() error('boom') end\ninner()", _ => { }, default);
        Check(error?.Contains("boom") == true && error.Contains("inner"), "runtime errors include a Luau traceback");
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
