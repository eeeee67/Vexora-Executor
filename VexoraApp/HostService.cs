using System.Diagnostics;
using System.Text;

namespace VexoraApp;

internal static class HostService
{
    public static async Task<string?> ExecuteScriptAsync(
        string script, Action<string> log, CancellationToken cancellationToken)
    {
        if (script.Contains('\0') || Encoding.UTF8.GetByteCount(script) > 1024 * 1024)
            throw new ArgumentException("Script must be UTF-8 text up to 1 MiB without NUL characters.");

        using var deadline = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        deadline.CancelAfter(TimeSpan.FromSeconds(8));
        deadline.Token.ThrowIfCancellationRequested();
        using var pipe = new NamedPipeClient();
        using var process = new Process
        {
            StartInfo = new ProcessStartInfo
            {
                FileName = Path.Combine(AppContext.BaseDirectory, "Native", "VexoraHost.exe"),
                UseShellExecute = false,
                CreateNoWindow = true,
            }
        };
        process.StartInfo.ArgumentList.Add(pipe.Name);
        process.Start();
        try
        {
            await pipe.ConnectAsync(process.Id, deadline.Token).ConfigureAwait(false);
            var result = await pipe.ExecuteAsync(Encoding.UTF8.GetBytes(script), log, deadline.Token)
                .ConfigureAwait(false);
            await process.WaitForExitAsync(deadline.Token).ConfigureAwait(false);
            if (process.ExitCode != 0)
                throw new IOException($"VexoraHost exited with code {process.ExitCode}.");
            return result;
        }
        catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
        {
            throw new TimeoutException("VexoraHost exceeded its startup or execution deadline.");
        }
        finally
        {
            if (!process.HasExited)
            {
                try { process.Kill(); }
                catch (InvalidOperationException) when (process.HasExited) { }
                await process.WaitForExitAsync().ConfigureAwait(false);
            }
        }
    }
}
