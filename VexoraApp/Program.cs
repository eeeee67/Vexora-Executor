using System;
using System.IO;
using System.Windows.Forms;

namespace VexoraApp;

internal static class Program
{
    private static readonly string CrashDirectory = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Vexora", "Logs");

    [STAThread]
    private static int Main(string[] args)
    {
        if (args is ["--verify-runtime"])
            return VerifyRuntime();
        Application.SetHighDpiMode(HighDpiMode.PerMonitorV2);
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        Application.SetUnhandledExceptionMode(UnhandledExceptionMode.CatchException);
        Application.ThreadException += (_, e) =>
        {
            string? log = WriteCrashLog("UI thread", e.Exception);
            try
            {
                MessageBox.Show(
                    $"Vexora recovered from an unexpected error.{Environment.NewLine}{e.Exception.Message}" +
                    (log is null ? string.Empty : $"{Environment.NewLine}{Environment.NewLine}Details: {log}"),
                    "Vexora", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
            catch (Exception) { }
        };
        AppDomain.CurrentDomain.UnhandledException += (_, e) =>
        {
            if (e.ExceptionObject is Exception error) WriteCrashLog("AppDomain", error);
        };
        TaskScheduler.UnobservedTaskException += (_, e) =>
        {
            WriteCrashLog("Task", e.Exception);
            e.SetObserved();
        };
        Application.Run(new MainWindow());
        return 0;
    }

    internal static string? WriteCrashLog(string source, Exception error)
    {
        try
        {
            Directory.CreateDirectory(CrashDirectory);
            string path = Path.Combine(CrashDirectory, $"crash-{DateTime.Now:yyyyMMdd-HHmmss-fff}.txt");
            File.WriteAllText(path, $"{DateTime.Now:O} · {source}{Environment.NewLine}{error}{Environment.NewLine}");
            return path;
        }
        catch (Exception) { return null; }
    }

    private static int VerifyRuntime()
    {
        try
        {
            var output = new List<string>();
            var error = HostService.ExecuteScriptAsync(
                "local result: number = 6 * 7\nprint('VEXORA_RUNTIME_OK', result)",
                output.Add, default).GetAwaiter().GetResult();
            if (error != null || !output.SequenceEqual(["VEXORA_RUNTIME_OK\t42"]))
                throw new InvalidOperationException(error ?? "Unexpected runtime output.");
            Console.WriteLine(output[0]);
            return 0;
        }
        catch (Exception error)
        {
            Console.Error.WriteLine(error.Message);
            return 1;
        }
    }
}
