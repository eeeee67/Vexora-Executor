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
    }

    public async Task<string?> ExecuteAsync(byte[] source, Action<string> log, CancellationToken token)
    {
        byte[] header = new byte[8];
        BinaryPrimitives.WriteInt32LittleEndian(header, source.Length);
        await _pipe.WriteAsync(header.AsMemory(0, 4), token).ConfigureAwait(false);
        await _pipe.WriteAsync(source, token).ConfigureAwait(false);

        while (true)
        {
            await _pipe.ReadExactlyAsync(header, token).ConfigureAwait(false);
            int type = BinaryPrimitives.ReadInt32LittleEndian(header);
            int length = BinaryPrimitives.ReadInt32LittleEndian(header.AsSpan(4));
            if (length < 0 || length > 65536)
                throw new IOException("Invalid runtime response length.");
            byte[] payload = new byte[length];
            await _pipe.ReadExactlyAsync(payload, token).ConfigureAwait(false);
            string message = Encoding.UTF8.GetString(payload);

            switch (type)
            {
                case 1: log(message); break;
                case 2 when length == 0: return null;
                case 3: return message;
                default: throw new IOException("Invalid runtime response type.");
            }
        }
    }

    public void Dispose() => _pipe.Dispose();
}
