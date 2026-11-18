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
        RuntimeTests().GetAwaiter().GetResult();
        StabilityTests().GetAwaiter().GetResult();
        using var scratch = new ScratchDirectory();
        using var window = new MainWindow(scratch.Path);
        window.Show();
        Application.DoEvents();
        SynchronizationContext.SetSynchronizationContext(new WindowsFormsSynchronizationContext());
        var controls = Descendants(window).ToArray();
        var executor = controls.OfType<ExecutorPanel>().Single();
        var sidebar = controls.OfType<Button>().Where(button => button.Tag is string).ToArray();
        Check(sidebar.Length == 6, "six navigation buttons");
        foreach (var button in sidebar)
        {
            button.PerformClick();
            Application.DoEvents();
            Check(button.BackColor == Theme.ElectricViolet, $"navigate to {button.Tag}");
        }
        sidebar.Single(button => (string?)button.Tag == "Executor").PerformClick();
        Check(executor.Visible, "returned to editor");
        Check(executor.Width > 500 && executor.Height > 250, "editor layout");
        window.Size = new Size(1500, 1000);
        Application.DoEvents();
        var tabs = Descendants(executor).OfType<TabControl>().Single();
        var path = Path.Combine(scratch.Path, "smoke-test.luau");
        File.WriteAllText(path, "local message: string = 'editor smoke test'\nprint(message)");
        Check(executor.LoadScript(path), "load script from disk");
        var editor = tabs.SelectedTab!.Controls.OfType<RichTextBox>().Single();
        editor.AppendText("\n-- updated");
        Check(executor.SaveCurrentFile() && File.ReadAllText(path).EndsWith("-- updated"), "save back to loaded file");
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
        if (args.Length > 0)
            Capture(window, args[0]);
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
        if (args.Length > 0)
            LayoutMatrix(Path.GetDirectoryName(args[0])!, scratch.Path);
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
        foreach (var size in new[] { new Size(1920, 1080), new Size(2560, 1440), new Size(3440, 1440) })
        {
            using var window = new MainWindow(Path.Combine(scratch, "layout"));
            window.Show();
            Application.DoEvents();
            int actualDpi = window.DeviceDpi;
            if (actualDpi != dpi)
                window.Scale(new SizeF(dpi / (float)actualDpi, dpi / (float)actualDpi));
            window.ClientSize = size;
            Application.DoEvents();
            var buttons = Toolbar(Descendants(window).OfType<ExecutorPanel>().Single());
            Check(window.ClientSize == size && buttons.Length == 6 &&
                buttons.All(b => b.Visible && b.Parent!.ClientRectangle.Contains(b.Bounds)) &&
                buttons.Select(b => b.Top).Distinct().Count() == 1 &&
                buttons.Zip(buttons.Skip(1), (a, b) => a.Right <= b.Left).All(ok => ok),
                $"layout {size.Width}x{size.Height}, requested scale {dpi * 100 / 96}%, " +
                $"Windows DPI {actualDpi} ({(dpi == actualDpi ? "native DPI" : "scaled layout")})");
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
