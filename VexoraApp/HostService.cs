using System.Diagnostics;
using System.Text;

namespace VexoraApp;

internal static class HostService
{
    public static async Task<string?> ExecuteScriptAsync(
        string script, Action<string> log, CancellationToken cancellationToken)
    {
        await using var connection = await HostConnection.OpenAsync(cancellationToken).ConfigureAwait(false);
        return await connection.ExecuteAsync(script, log, cancellationToken).ConfigureAwait(false);
    }
}

internal sealed class HostConnection : IRuntimeConnection
{
    private readonly NamedPipeClient _pipe;
    private readonly Process _process;
    private bool _disposed;

    private HostConnection(NamedPipeClient pipe, Process process)
    {
        _pipe = pipe;
        _process = process;
    }

    public bool HasExited => _disposed || _process.HasExited;
    public string RuntimeVersion => _pipe.RuntimeVersion;
    public string Describe()
    {
        if (HasExited) return "Host stopped";
        _process.Refresh();
        var modules = _process.Modules.Cast<ProcessModule>().Select(module => module.ModuleName)
            .Where(name => name is "VexoraHost.exe" or "VexoraRuntime.dll");
        return $"Host PID {_process.Id}\n{_process.WorkingSet64 / (1024 * 1024)} MiB working set · {_process.TotalProcessorTime.TotalMilliseconds:F0} ms CPU\n" +
            string.Join("\n", modules);
    }

    private static string HostPath => Path.Combine(AppContext.BaseDirectory, "Native", "VexoraHost.exe");

    public static string? CheckDeployment()
    {
        var runtimePath = Path.Combine(AppContext.BaseDirectory, "Native", "VexoraRuntime.dll");
        var missing = new[] { HostPath, runtimePath }.Where(path => !File.Exists(path)).ToArray();
        return missing.Length == 0 ? null :
            $"Missing Vexora deployment file(s): {string.Join(", ", missing)}. Extract the entire Release ZIP beside VexoraApp.exe.";
    }

    public static async Task<HostConnection> OpenAsync(CancellationToken token, string? hostPath = null)
    {
        if (hostPath is null && CheckDeployment() is { } dependencyError)
            throw new FileNotFoundException(dependencyError);

        using var deadline = CancellationTokenSource.CreateLinkedTokenSource(token);
        deadline.CancelAfter(TimeSpan.FromSeconds(8));
        token.ThrowIfCancellationRequested();
        var pipe = new NamedPipeClient();
        var info = new ProcessStartInfo
        {
            FileName = hostPath ?? HostPath,
            UseShellExecute = false,
            CreateNoWindow = true,
        };
        info.ArgumentList.Add(pipe.Name);
        HostConnection? connection = null;
        try
        {
            var process = Process.Start(info) ?? throw new IOException("Unable to start VexoraHost.");
            connection = new HostConnection(pipe, process);
            await pipe.ConnectAsync(process.Id, deadline.Token).ConfigureAwait(false);
            return connection;
        }
        catch (Exception error)
        {
            if (connection != null)
                await connection.DisposeAsync().ConfigureAwait(false);
            else
                pipe.Dispose();

            if (error is OperationCanceledException && !token.IsCancellationRequested)
                throw new TimeoutException("VexoraHost did not initialize within eight seconds.", error);
            throw;
        }
    }

    public async Task<string?> ExecuteAsync(string script, Action<string> log, CancellationToken token,
        bool validate = false, int timeoutSeconds = 8)
    {
        if (script.Contains('\0') || Encoding.UTF8.GetByteCount(script) > 1024 * 1024)
            throw new ArgumentException("Script must be UTF-8 text up to 1 MiB without NUL characters.");

        using var deadline = CancellationTokenSource.CreateLinkedTokenSource(token);
        deadline.CancelAfter(TimeSpan.FromSeconds(Math.Clamp(timeoutSeconds, 4, 8)));
        try
        {
            using var abort = deadline.Token.Register(AbortProcess);
            var result = await _pipe.ExecuteAsync(Encoding.UTF8.GetBytes(script), log, deadline.Token, validate).ConfigureAwait(false);
            deadline.Token.ThrowIfCancellationRequested();
            return result;
        }
        catch (Exception error) when (error is IOException or OperationCanceledException)
        {
            await DisposeAsync().ConfigureAwait(false);
            token.ThrowIfCancellationRequested();
            if (error is OperationCanceledException && !token.IsCancellationRequested)
                throw new TimeoutException("VexoraHost exceeded its execution deadline.", error);
            throw;
        }
    }

    private void AbortProcess()
    {
        try { _process.Kill(); }
        catch (InvalidOperationException) { }
        catch (System.ComponentModel.Win32Exception) when (_process.HasExited) { }
    }

    public async ValueTask DisposeAsync()
    {
        if (_disposed) return;
        _disposed = true;
        _pipe.Dispose();
        using var grace = new CancellationTokenSource(TimeSpan.FromMilliseconds(350));
        try
        {
            await _process.WaitForExitAsync(grace.Token).ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            try { _process.Kill(); }
            catch (InvalidOperationException) when (_process.HasExited) { }
            await _process.WaitForExitAsync().ConfigureAwait(false);
        }
        finally { _process.Dispose(); }
    }
}
