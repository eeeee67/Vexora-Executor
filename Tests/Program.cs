using VexoraApp;

internal static class Program
{
    [STAThread]
    private static void Main(string[] args)
    {
        RuntimeTests().GetAwaiter().GetResult();
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        using var window = new MainWindow();
        window.Show();
        Application.DoEvents();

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
        Check(executor.Bounds.Width > 500 && executor.Bounds.Height > 250, "editor layout");
        window.Size = new Size(1100, 700);
        Application.DoEvents();
        var editor = Descendants(executor).OfType<TabControl>().Single();
        var scratch = Directory.CreateTempSubdirectory("vexora-tests-");
        var path = Path.Combine(scratch.FullName, "smoke-test.luau");
        try
        {
            File.WriteAllText(path, "local message: string = 'editor smoke test'\nprint(message)");
            Check(executor.LoadScript(path), "load script from disk");
            var loadedEditor = editor.SelectedTab!.Controls.OfType<RichTextBox>().Single();
            loadedEditor.AppendText("\n-- updated");
            Check(executor.SaveCurrentFile() && File.ReadAllText(path).EndsWith("-- updated"), "save back to loaded file");
        }
        finally { scratch.Delete(recursive: true); }
        Check(editor.TabCount == 2, "loaded file in a second tab");
        var output = Descendants(window).OfType<ConsolePanel>().SelectMany(Descendants).OfType<RichTextBox>().Single();
        Descendants(executor).OfType<Button>().Single(button => button.Text == "Run").PerformClick();
        var timer = System.Diagnostics.Stopwatch.StartNew();
        while (!output.Text.Contains("Execution completed.") && timer.Elapsed < TimeSpan.FromSeconds(10))
        {
            Application.DoEvents();
            Thread.Sleep(15);
        }
        Check(output.Text.Contains("editor smoke test") && output.Text.Contains("Execution completed."),
            "Run button streams real output to the console");
        if (args.Length > 0)
        {
            using var screenshot = new Bitmap(window.ClientSize.Width, window.ClientSize.Height);
            window.DrawToBitmap(screenshot, window.ClientRectangle);
            screenshot.Save(args[0], System.Drawing.Imaging.ImageFormat.Png);
        }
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
