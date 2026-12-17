using System.Buffers.Binary;
using System.Diagnostics;
using System.IO.Pipes;
using System.Security.Principal;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

namespace VexoraApp;

public interface IRuntimeConnection : IAsyncDisposable
{
    bool HasExited { get; }
    string RuntimeVersion { get; }
    string Describe();
    Task<string?> ExecuteAsync(string script, Action<string> log, CancellationToken token,
        bool validate = false, int timeoutSeconds = 8);
}

/// <summary>
/// Connects to the named-pipe server hosted by VexoraRuntime.dll inside the
/// injected RobloxPlayerBeta.exe process. Scripts are executed on the game
/// thread by VexoraRuntime_Heartbeat.
/// </summary>
internal sealed class RobloxRuntimeConnection : IRuntimeConnection
{
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool GetNamedPipeServerProcessId(SafePipeHandle pipe, out uint processId);

    private readonly int _pid;
    private readonly NamedPipeClientStream _pipe;
    private readonly SemaphoreSlim _gate = new(1, 1);
    private bool _disposed;
    private bool _broken;

    public string RuntimeVersion { get; private set; } = "unknown";
    public bool HasExited
    {
        get
        {
            if (_disposed || _broken) return true;
            try
            {
                using var process = Process.GetProcessById(_pid);
                return process.HasExited;
            }
            catch (ArgumentException) { return true; }
            catch (InvalidOperationException) { return true; }
        }
    }

    private RobloxRuntimeConnection(int pid, NamedPipeClientStream pipe)
    {
        _pid = pid;
        _pipe = pipe;
    }

    public static string PipeName(int pid) => $"VexoraRoblox-{pid}";

    public static async Task<RobloxRuntimeConnection> OpenAsync(int pid, CancellationToken token,
        int timeoutMs = 4000)
    {
        if (pid <= 0)
            throw new ArgumentOutOfRangeException(nameof(pid));
        using var deadline = CancellationTokenSource.CreateLinkedTokenSource(token);
        deadline.CancelAfter(Math.Clamp(timeoutMs, 200, 15000));
        Exception? lastError = null;
        while (!deadline.IsCancellationRequested)
        {
            token.ThrowIfCancellationRequested();
            var stream = new NamedPipeClientStream(".", PipeName(pid), PipeDirection.InOut,
                PipeOptions.Asynchronous, TokenImpersonationLevel.Impersonation);
            try
            {
                await stream.ConnectAsync(deadline.Token).ConfigureAwait(false);
                if (GetNamedPipeServerProcessId(stream.SafePipeHandle, out uint serverPid) && serverPid != (uint)pid)
                    throw new IOException($"Runtime pipe belongs to PID {serverPid}, expected PID {pid}.");
                var connection = new RobloxRuntimeConnection(pid, stream);
                try
                {
                    await connection.ReadReadyAsync(deadline.Token).ConfigureAwait(false);
                    return connection;
                }
                catch
                {
                    stream.Dispose();
                    throw;
                }
            }
            catch (OperationCanceledException) when (!token.IsCancellationRequested)
            {
                stream.Dispose();
                break;
            }
            catch (TimeoutException error)
            {
                lastError = error;
                stream.Dispose();
            }
            catch (IOException error) when (!deadline.IsCancellationRequested)
            {
                lastError = error;
                stream.Dispose();
                try { await Task.Delay(75, deadline.Token).ConfigureAwait(false); }
                catch (OperationCanceledException) { break; }
            }
            catch
            {
                stream.Dispose();
                throw;
            }
        }
        token.ThrowIfCancellationRequested();
        throw new TimeoutException(
            $"Vexora runtime pipe for Roblox PID {pid} did not respond" +
            (lastError is null ? "." : $": {lastError.Message}"), lastError);
    }

    private async Task ReadReadyAsync(CancellationToken token)
    {
        var (type, message) = await ReadFrameAsync(token).ConfigureAwait(false);
        if (type != 4)
            throw new IOException(type == 3 ? message : "Invalid runtime readiness response.");
        RuntimeVersion = string.IsNullOrWhiteSpace(message) ? "unknown" : message;
    }

    public async Task<string?> ExecuteAsync(string script, Action<string> log, CancellationToken token,
        bool validate = false, int timeoutSeconds = 8)
    {
        if (_disposed || _broken)
            throw new IOException("Roblox runtime connection is closed.");
        if (script.Contains('\0') || Encoding.UTF8.GetByteCount(script) > 1024 * 1024)
            throw new ArgumentException("Script must be UTF-8 text up to 1 MiB without NUL characters.");

        await _gate.WaitAsync(token).ConfigureAwait(false);
        try
        {
            using var deadline = CancellationTokenSource.CreateLinkedTokenSource(token);
            deadline.CancelAfter(TimeSpan.FromSeconds(Math.Clamp(timeoutSeconds, 4, 8)));
            try
            {
                byte[] source = Encoding.UTF8.GetBytes(script);
                byte[] header = new byte[4];
                BinaryPrimitives.WriteUInt32LittleEndian(header, (uint)source.Length | (validate ? 0x80000000u : 0));
                await _pipe.WriteAsync(header, deadline.Token).ConfigureAwait(false);
                if (source.Length != 0)
                    await _pipe.WriteAsync(source, deadline.Token).ConfigureAwait(false);
                while (true)
                {
                    var (type, message) = await ReadFrameAsync(deadline.Token).ConfigureAwait(false);
                    switch (type)
                    {
                        case 1: log(message); break;
                        case 2 when message.Length == 0: return null;
                        case 3: return message;
                        default: throw new IOException("Invalid runtime response type.");
                    }
                }
            }
            catch (OperationCanceledException) when (!token.IsCancellationRequested)
            {
                _broken = true;
                throw new TimeoutException("Roblox runtime exceeded its execution deadline.");
            }
            catch (OperationCanceledException)
            {
                _broken = true;
                throw;
            }
            catch (IOException)
            {
                _broken = true;
                throw;
            }
        }
        finally
        {
            _gate.Release();
        }
    }

    private async Task<(int Type, string Message)> ReadFrameAsync(CancellationToken token)
    {
        byte[] header = new byte[8];
        await _pipe.ReadExactlyAsync(header, token).ConfigureAwait(false);
        int type = BinaryPrimitives.ReadInt32LittleEndian(header);
        int length = BinaryPrimitives.ReadInt32LittleEndian(header.AsSpan(4));
        if (length < 0 || length > 65536)
            throw new IOException("Invalid runtime response length.");
        byte[] payload = new byte[length];
        await _pipe.ReadExactlyAsync(payload, token).ConfigureAwait(false);
        return (type, Encoding.UTF8.GetString(payload));
    }

    public string Describe()
    {
        if (_disposed || _broken) return "Roblox runtime disconnected";
        int memory = 0;
        try
        {
            using var process = Process.GetProcessById(_pid);
            memory = (int)(process.WorkingSet64 / (1024 * 1024));
            return $"RobloxPlayerBeta.exe · PID {_pid}\nVexoraRuntime.dll {RuntimeVersion} · {memory} MiB working set\n" +
                "Game-thread Luau execution via Heartbeat";
        }
        catch (ArgumentException) { return "Roblox process exited"; }
        catch (InvalidOperationException) { return "Roblox process exited"; }
    }

    public async ValueTask DisposeAsync()
    {
        if (_disposed) return;
        _disposed = true;
        _gate.Dispose();
        await _pipe.DisposeAsync().ConfigureAwait(false);
    }
}
