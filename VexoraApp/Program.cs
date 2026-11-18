using System;
using System.Windows.Forms;

namespace VexoraApp;

internal static class Program
{
    [STAThread]
    private static int Main(string[] args)
    {
        if (args is ["--verify-runtime"])
            return VerifyRuntime();
        Application.SetHighDpiMode(HighDpiMode.PerMonitorV2);
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        Application.Run(new MainWindow());
        return 0;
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
