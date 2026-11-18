using System.Text.Json;

namespace VexoraApp;

internal sealed record EditorDraft(string Name, string? Path, string Text);

internal sealed class DraftJournal : IDisposable
{
    private readonly string _path;
    private readonly FileStream _lease;

    public DraftJournal(string directory)
    {
        Directory.CreateDirectory(directory);
        _path = Path.Combine(directory, "editor-drafts.json");
        _lease = new FileStream(_path + ".lock", FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
    }

    public EditorDraft[] Read()
    {
        if (!File.Exists(_path))
            return [];
        using var input = File.OpenRead(_path);
        if (input.Length > 32 * 1024 * 1024)
            throw new IOException("The recovery journal exceeds 32 MiB.");
        return JsonSerializer.Deserialize<EditorDraft[]>(input) ?? [];
    }

    public void Write(EditorDraft[] drafts)
    {
        if (drafts.Length == 0)
        {
            File.Delete(_path);
            return;
        }

        byte[] json = JsonSerializer.SerializeToUtf8Bytes(drafts);
        if (json.Length > 32 * 1024 * 1024)
            throw new IOException("The recovery journal exceeds 32 MiB.");
        ReplaceFile(_path, json);
    }

    public static void ReplaceFile(string destination, ReadOnlySpan<byte> bytes)
    {
        string temporary = destination + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            using (var stream = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                stream.Write(bytes);
                stream.Flush(flushToDisk: true);
            }
            File.Move(temporary, destination, overwrite: true);
        }
        finally
        {
            if (File.Exists(temporary))
                File.Delete(temporary);
        }
    }

    public void Dispose() => _lease.Dispose();
}
