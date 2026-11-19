using System.ComponentModel;
using System.Diagnostics;

namespace VexoraApp;

internal sealed record RobloxClient(int Pid, string Name, DateTime? Started);
internal sealed record RobloxClientDetails(RobloxClient Client, string? Path, string? Note);

internal static class RobloxProcessReader
{
    private static readonly string[] Names = ["RobloxPlayerBeta", "RobloxPlayer"];

    public static IReadOnlyList<RobloxClient> Scan(CancellationToken token)
    {
        var clients = new List<RobloxClient>();
        foreach (string name in Names)
        {
            token.ThrowIfCancellationRequested();
            var processes = Process.GetProcessesByName(name);
            try
            {
                foreach (var process in processes)
                {
                    token.ThrowIfCancellationRequested();
                    try
                    {
                        string actualName = process.ProcessName;
                        if (!Names.Contains(actualName, StringComparer.OrdinalIgnoreCase)) continue;
                        var started = ReadStart(process);
                        if (!process.HasExited)
                            clients.Add(new(process.Id, actualName + ".exe", started));
                    }
                    catch (Exception error) when (error is Win32Exception or UnauthorizedAccessException)
                    {
                        // The name-filtered snapshot is still useful when the handle cannot be opened.
                        clients.Add(new(process.Id, name + ".exe", null));
                    }
                    catch (InvalidOperationException) { /* Exited during inspection. */ }
                }
            }
            finally
            {
                foreach (var process in processes) process.Dispose();
            }
        }
        return clients.DistinctBy(client => client.Pid).OrderBy(client => client.Pid).ToArray();
    }

    internal static DateTime? ReadStart(Process process)
    {
        try { return process.StartTime; }
        catch (Win32Exception) { return null; }
        catch (UnauthorizedAccessException) { return null; }
    }

    public static RobloxClientDetails Inspect(RobloxClient client, CancellationToken token)
    {
        token.ThrowIfCancellationRequested();
        try
        {
            using var process = Process.GetProcessById(client.Pid);
            if (!string.Equals(process.ProcessName + ".exe", client.Name, StringComparison.OrdinalIgnoreCase))
                return new(client, null, "This process has exited or the PID now belongs to a different process.");

            DateTime? started = ReadStart(process);
            if (client.Started != null && started != client.Started)
                return new(client, null, "The original process could not be verified. Refresh and select it again.");

            string? path = process.MainModule?.FileName;
            return new(client with { Started = started }, path, path == null ? "Executable path unavailable." : null);
        }
        catch (Exception error) when (error is ArgumentException or InvalidOperationException)
        {
            return new(client, null, "The process exited before inspection completed.");
        }
        catch (Exception error) when (error is Win32Exception or UnauthorizedAccessException or NotSupportedException)
        {
            return new(client, null, "Windows did not allow access to executable details.");
        }
    }
}
