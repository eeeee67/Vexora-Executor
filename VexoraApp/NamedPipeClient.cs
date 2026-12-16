using System.Buffers.Binary;
using System.IO.Pipes;
using System.Runtime.InteropServices;
using System.Text;

namespace VexoraApp;

internal sealed class NamedPipeClient : IDisposable
{
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool GetNamedPipeClientProcessId(
        Microsoft.Win32.SafeHandles.SafePipeHandle pipe, out uint processId);

    private readonly NamedPipeServerStream _pipe;

    public string Name { get; } = "Vexora-" + Guid.NewGuid().ToString("N");
    public string RuntimeVersion { get; private set; } = "unknown";

    public NamedPipeClient()
    {
        _pipe = new NamedPipeServerStream(Name, PipeDirection.InOut, 1,
            PipeTransmissionMode.Byte, PipeOptions.Asynchronous | PipeOptions.CurrentUserOnly);
    }

    public async Task ConnectAsync(int expectedPid, CancellationToken token)
    {
        await _pipe.WaitForConnectionAsync(token).ConfigureAwait(false);
        if (!GetNamedPipeClientProcessId(_pipe.SafePipeHandle, out uint pid) || pid != expectedPid)
            throw new IOException("Unexpected runtime pipe peer.");
        var (type, message) = await ReadFrameAsync(token).ConfigureAwait(false);
        if (type != 4)
            throw new IOException(type == 3 ? message : "Invalid runtime readiness response.");
        RuntimeVersion = string.IsNullOrWhiteSpace(message) ? "unknown" : message;
    }

    public async Task<string?> ExecuteAsync(byte[] source, Action<string> log, CancellationToken token, bool validate = false)
    {
        byte[] header = new byte[4];
        BinaryPrimitives.WriteUInt32LittleEndian(header, (uint)source.Length | (validate ? 0x80000000u : 0));
        await _pipe.WriteAsync(header, token).ConfigureAwait(false);
        await _pipe.WriteAsync(source, token).ConfigureAwait(false);

        while (true)
        {
            var (type, message) = await ReadFrameAsync(token).ConfigureAwait(false);
            switch (type)
            {
                case 1: log(message); break;
                case 2 when message.Length == 0: return null;
                case 3: return message;
                default: throw new IOException("Invalid runtime response type.");
            }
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

    public void Dispose() => _pipe.Dispose();
}
