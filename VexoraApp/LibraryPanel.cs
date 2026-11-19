using System;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Windows.Forms;

namespace VexoraApp;

public class LibraryPanel : Panel
{
    public event Action<string>? ScriptOpenRequested;
    private TreeView _libraryTree = null!;
    private TextBox _searchBox = null!;
    private CheckBox _favoritesOnly = null!;
    private Label _statusLabel = null!;

    private readonly SettingsManager _settings;
    private string LibraryRoot => string.IsNullOrWhiteSpace(_settings.Settings.ScriptLibraryLocation)
        ? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Vexora", "Scripts")
        : _settings.Settings.ScriptLibraryLocation;
    private List<string> Favorites => _settings.Settings.LibraryFavorites ??= new();
    private Dictionary<string, string> Tags => _settings.Settings.LibraryTags ??= new(StringComparer.OrdinalIgnoreCase);
    private bool _recentOnly;
    private int _order;

    public LibraryPanel(SettingsManager? settings = null)
    {
        _settings = settings ?? new SettingsManager();
        BackColor = Theme.Graphite;
        Dock = DockStyle.Fill;
        Padding = new Padding(10);
        BuildUI();
        PopulateLibrary();
    }

    private void BuildUI()
    {
        // Toolbar
        var toolbar = new Panel
        {
            Dock = DockStyle.Top,
            Height = 60,
            BackColor = Theme.Obsidian,
        };

        _searchBox = new TextBox
        {
            PlaceholderText = "Search scripts...",
            Font = Theme.NavFont,
            BackColor = Theme.SurfaceHover,
            ForeColor = Theme.SoftSilver,
            BorderStyle = BorderStyle.None,
            Size = new Size(200, 28),
            Location = new Point(10, 16),
        };
        _searchBox.TextChanged += (_, _) => FilterLibrary();

        _favoritesOnly = new CheckBox
        {
            Text = "Favorites",
            Font = Theme.NavFont,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.Obsidian,
            Size = new Size(80, 24),
            Location = new Point(221, 19),
        };
        _favoritesOnly.CheckedChanged += (_, _) => FilterLibrary();

        var btnNew = new Button
        {
            Text = "New",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.ElectricViolet,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(70, 28),
            Location = new Point(312, 16),
            Cursor = Cursors.Hand,
        };
        btnNew.Click += (_, _) => HandleFileAction(CreateNewScript);

        var btnImport = new Button
        {
            Text = "Import",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(70, 28),
            Location = new Point(392, 16),
            Cursor = Cursors.Hand,
        };
        btnImport.Click += (_, _) => HandleFileAction(ImportScript);

        var btnExport = new Button
        {
            Text = "Export",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(70, 28),
            Location = new Point(472, 16),
            Cursor = Cursors.Hand,
        };
        btnExport.Click += (_, _) => ExportScript();

        toolbar.Controls.Add(_searchBox);
        toolbar.Controls.Add(_favoritesOnly);
        toolbar.Controls.Add(btnNew);
        toolbar.Controls.Add(btnImport);
        toolbar.Controls.Add(btnExport);

        // Library tree
        _libraryTree = new TreeView
        {
            Dock = DockStyle.Fill,
            BackColor = Theme.Obsidian,
            ForeColor = Theme.SoftSilver,
            Font = Theme.NavFont,
            BorderStyle = BorderStyle.None,
            Indent = 14,
            HideSelection = false,
            ShowNodeToolTips = true,
        };
        _libraryTree.NodeMouseDoubleClick += (_, e) =>
        {
            if (e.Node?.Tag is string path)
                ScriptOpenRequested?.Invoke(path);
        };
        _libraryTree.KeyDown += (_, e) =>
        {
            if (e.KeyCode == Keys.Enter)
                OnScriptSelected();
        };

        // Bottom action panel
        var bottomPanel = new Panel
        {
            Dock = DockStyle.Bottom,
            Height = 40,
            BackColor = Theme.Obsidian,
        };

        var btnRename = new Button
        {
            Text = "Rename",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(70, 28),
            Location = new Point(10, 6),
            Cursor = Cursors.Hand,
            Enabled = false,
        };
        btnRename.Click += (_, _) => HandleFileAction(RenameSelectedScript);

        var btnDelete = new Button
        {
            Text = "Delete",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.ErrorRed,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(70, 28),
            Location = new Point(90, 6),
            Cursor = Cursors.Hand,
            Enabled = false,
        };
        btnDelete.Click += (_, _) => HandleFileAction(DeleteSelectedScript);

        var btnRefresh = new Button
        {
            Text = "Refresh",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.CyanAccent,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(70, 28),
            Location = new Point(170, 6),
            Cursor = Cursors.Hand,
        };
        btnRefresh.Click += (_, _) => PopulateLibrary();

        _statusLabel = new Label
        {
            Text = "0 scripts",
            Font = Theme.StatusFont,
            ForeColor = Theme.MutedSilver,
            AutoSize = false,
            Size = new Size(200, 20),
            Location = new Point(260, 10),
            TextAlign = ContentAlignment.MiddleLeft,
        };

        bottomPanel.Controls.Add(btnRename);
        bottomPanel.Controls.Add(btnDelete);
        bottomPanel.Controls.Add(btnRefresh);
        bottomPanel.Controls.Add(_statusLabel);

        var menu = new ContextMenuStrip();
        menu.Items.Add("New folder", null, (_, _) => HandleFileAction(() => ChooseFolder(createOnly: true)));
        menu.Items.Add("Move to folder", null, (_, _) => HandleFileAction(() => ChooseFolder(createOnly: false)));
        menu.Items.Add("Preview selected script", null, (_, _) => HandleFileAction(PreviewScript));
        menu.Items.Add("Duplicate selected script", null, (_, _) => HandleFileAction(() => CopyScript(template: false)));
        menu.Items.Add("Save selected script as template", null, (_, _) => HandleFileAction(() => CopyScript(template: true)));
        var sort = new ToolStripMenuItem("Sort scripts");
        foreach (var (label, order) in new[] { ("Name", 0), ("Recently modified", 1), ("Size", 2) })
            sort.DropDownItems.Add(label, null, (_, _) => { _order = order; FilterLibrary(); });
        menu.Items.Add(sort);
        var recent = new ToolStripMenuItem("Show recently used only") { CheckOnClick = true };
        recent.CheckedChanged += (_, _) => { _recentOnly = recent.Checked; FilterLibrary(); };
        menu.Items.Add(recent);
        menu.Items.Add("Edit tags", null, (_, _) =>
        {
            if (_libraryTree.SelectedNode?.Tag is not string path) return;
            using var dialog = new InputDialog("Script tags", "Comma-separated tags", Tags.GetValueOrDefault(path, ""));
            if (dialog.ShowDialog(this) != DialogResult.OK) return;
            Tags[path] = dialog.Result.Trim();
            _settings.Save();
            FilterLibrary();
        });
        menu.Items.Add("Toggle favorite", null, (_, _) =>
        {
            if (_libraryTree.SelectedNode?.Tag is not string path) return;
            if (Favorites.RemoveAll(item => string.Equals(item, path, StringComparison.OrdinalIgnoreCase)) == 0)
                Favorites.Add(path);
            _settings.Save();
            FilterLibrary();
        });
        _libraryTree.ContextMenuStrip = menu;
        _libraryTree.NodeMouseClick += (_, e) => { if (e.Button == MouseButtons.Right) _libraryTree.SelectedNode = e.Node; };
        _libraryTree.AfterSelect += (_, _) =>
        {
            bool hasSelection = _libraryTree.SelectedNode?.Tag is string;
            btnRename.Enabled = hasSelection;
            btnDelete.Enabled = hasSelection;
        };

        Controls.Add(_libraryTree);
        Controls.Add(toolbar);
        Controls.Add(bottomPanel);
    }

    public void RefreshLibrary() => FilterLibrary();

    private void PreviewScript()
    {
        if (_libraryTree.SelectedNode?.Tag is not string path) return;
        if (new FileInfo(path).Length > 1024 * 1024) throw new IOException("Preview supports files up to 1 MiB.");
        using var dialog = new Form { Text = Path.GetFileName(path), ClientSize = new Size(550, 370),
            StartPosition = FormStartPosition.CenterParent };
        dialog.Controls.Add(new RichTextBox { Dock = DockStyle.Fill, ReadOnly = true, Text = File.ReadAllText(path),
            BackColor = Theme.Obsidian, ForeColor = Theme.SoftSilver, Font = Theme.EditorFont });
        dialog.ShowDialog(this);
    }

    private void CopyScript(bool template)
    {
        if (_libraryTree.SelectedNode?.Tag is not string path) return;
        string folder = template ? OpenLibraryFolder("Templates") : Path.GetDirectoryName(path)!;
        string name = Path.GetFileNameWithoutExtension(path) + (template ? "-template" : "-copy") + Path.GetExtension(path);
        File.Copy(path, Path.Combine(folder, name), overwrite: false);
        FilterLibrary();
    }

    private void HandleFileAction(Action action)
    {
        try { action(); }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or ArgumentException)
        {
            MessageBox.Show(this, error.Message, "Library file operation", MessageBoxButtons.OK, MessageBoxIcon.Warning);
        }
    }

    private string OpenLibraryFolder(string name)
    {
        string folder = Path.Combine(LibraryRoot, name);
        if (Directory.Exists(folder) && (File.GetAttributes(folder) & FileAttributes.ReparsePoint) != 0)
            throw new IOException("Choose a regular folder within your library.");
        Directory.CreateDirectory(folder);
        return folder;
    }

    private void ChooseFolder(bool createOnly)
    {
        string? path = _libraryTree.SelectedNode?.Tag as string;
        if (!createOnly && path is null) return;
        using var dialog = new InputDialog(createOnly ? "New folder" : "Move script", "Library folder name");
        if (dialog.ShowDialog(this) != DialogResult.OK || !IsValidScriptName(dialog.Result.Trim())) return;
        string folder = OpenLibraryFolder(dialog.Result.Trim());
        if (!createOnly && path != null)
        {
            string destination = Path.Combine(folder, Path.GetFileName(path));
            if (string.Equals(path, destination, StringComparison.OrdinalIgnoreCase)) return;
            File.Move(path, destination);
            MoveMetadata(path, destination);
        }
        FilterLibrary();
    }

    private void MoveMetadata(string from, string to)
    {
        if (Favorites.RemoveAll(path => string.Equals(path, from, StringComparison.OrdinalIgnoreCase)) > 0)
            Favorites.Add(to);
        if (Tags.Remove(from, out string? tags)) Tags[to] = tags;
        _settings.Save();
    }

    private void PopulateLibrary() => FilterLibrary();

    private void FilterLibrary()
    {
        if (_libraryTree is null || _statusLabel is null) return;
        _libraryTree.Nodes.Clear();
        string root = LibraryRoot;
        var folders = new List<string> { root };
        int total = 0;
        try
        {
            if (Directory.Exists(root))
                folders.AddRange(Directory.EnumerateDirectories(root).Where(path =>
                    (File.GetAttributes(path) & FileAttributes.ReparsePoint) == 0));
            string search = _searchBox.Text;
            foreach (string folder in folders)
            {
                if (!Directory.Exists(folder)) continue;
                var group = new TreeNode(folder == root ? "Library root" : Path.GetFileName(folder));
                var candidates = new DirectoryInfo(folder).EnumerateFiles()
                    .Where(info => (info.Attributes & FileAttributes.ReparsePoint) == 0 &&
                        (info.Extension.Equals(".lua", StringComparison.OrdinalIgnoreCase) ||
                         info.Extension.Equals(".luau", StringComparison.OrdinalIgnoreCase)));
                var ordered = _order switch
                {
                    1 => candidates.OrderByDescending(info => info.LastWriteTimeUtc),
                    2 => candidates.OrderByDescending(info => info.Length),
                    _ => candidates.OrderBy(info => info.Name, StringComparer.OrdinalIgnoreCase),
                };
                foreach (var info in ordered)
                {
                    string file = info.FullName;
                    bool favorite = Favorites.Contains(file, StringComparer.OrdinalIgnoreCase);
                    string tags = Tags.GetValueOrDefault(file, "");
                    if ((_favoritesOnly.Checked && !favorite) ||
                        (_recentOnly && !(_settings.Settings.RecentDocuments ?? []).Contains(file, StringComparer.OrdinalIgnoreCase)) ||
                        (!info.Name.Contains(search, StringComparison.OrdinalIgnoreCase) &&
                         !group.Text.Contains(search, StringComparison.OrdinalIgnoreCase) &&
                         !tags.Contains(search, StringComparison.OrdinalIgnoreCase))) continue;
                    group.Nodes.Add(new TreeNode((favorite ? "★  " : "") + info.Name)
                    {
                        Tag = file, ToolTipText = $"{info.Length:N0} bytes · modified {info.LastWriteTime:g}\n{tags}",
                    });
                    total++;
                }
                if (group.Nodes.Count > 0 || (search.Length == 0 && !_favoritesOnly.Checked && !_recentOnly))
                    _libraryTree.Nodes.Add(group);
            }
            _libraryTree.ExpandAll();
            _statusLabel.Text = $"{total} scripts";
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            _statusLabel.Text = "Library unavailable";
            _statusLabel.AccessibleDescription = error.Message;
        }
    }

    private void OnScriptSelected()
    {
        if (_libraryTree.SelectedNode?.Tag is string filePath && File.Exists(filePath))
        {
            ScriptOpenRequested?.Invoke(filePath);
        }
    }

    private void CreateNewScript()
    {
        using var dlg = new InputDialog("New Script", "Enter script name:");
        if (dlg.ShowDialog() == DialogResult.OK && !string.IsNullOrWhiteSpace(dlg.Result))
        {
            string name = dlg.Result.Trim();
            if (!IsValidScriptName(name)) return;
            if (!name.EndsWith(".lua") && !name.EndsWith(".luau"))
                name += ".lua";

            string libDir = OpenLibraryFolder("General");
            string fullPath = Path.Combine(libDir, name);

            if (File.Exists(fullPath))
            {
                MessageBox.Show("A script with this name already exists.", "Vexora",
                    MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }

            File.WriteAllText(fullPath, "-- New script\nprint(\"Hello, Vexora!\")\n");
            PopulateLibrary();
        }
    }

    private void RenameSelectedScript()
    {
        if (_libraryTree.SelectedNode?.Tag is not string oldPath || !File.Exists(oldPath)) return;

        string oldName = Path.GetFileName(oldPath);
        using var dlg = new InputDialog("Rename Script", "Enter new name:", oldName);
        if (dlg.ShowDialog() == DialogResult.OK && !string.IsNullOrWhiteSpace(dlg.Result))
        {
            string newName = dlg.Result.Trim();
            if (!IsValidScriptName(newName)) return;
            if (!newName.EndsWith(".lua") && !newName.EndsWith(".luau"))
                newName += ".lua";

            string newPath = Path.Combine(Path.GetDirectoryName(oldPath)!, newName);
            if (File.Exists(newPath))
            {
                MessageBox.Show("A script with this name already exists.", "Vexora",
                    MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }

            File.Move(oldPath, newPath);
            MoveMetadata(oldPath, newPath);
            PopulateLibrary();
        }
    }

    private static bool IsValidScriptName(string name)
    {
        if (name.Length > 0 && !name.EndsWith('.') && name.IndexOfAny(Path.GetInvalidFileNameChars()) < 0)
            return true;

        MessageBox.Show("Enter a filename without a directory.", "Vexora",
            MessageBoxButtons.OK, MessageBoxIcon.Warning);
        return false;
    }

    private void DeleteSelectedScript()
    {
        if (_libraryTree.SelectedNode?.Tag is not string filePath || !File.Exists(filePath)) return;

        string fileName = Path.GetFileName(filePath);
        var result = MessageBox.Show(
            $"Delete '{fileName}'?",
            "Vexora",
            MessageBoxButtons.YesNo,
            MessageBoxIcon.Warning);

        if (result == DialogResult.Yes)
        {
            File.Delete(filePath);
            PopulateLibrary();
        }
    }

    private void ImportScript()
    {
        using var dlg = new OpenFileDialog
        {
            Filter = "Lua/Luau files (*.lua;*.luau)|*.lua;*.luau|All files (*.*)|*.*",
            Title = "Import Script",
            Multiselect = true,
        };
        if (dlg.ShowDialog() == DialogResult.OK)
        {
            string libDir = OpenLibraryFolder("General");

            foreach (string srcFile in dlg.FileNames)
            {
                string fileName = Path.GetFileName(srcFile);
                if (!new[] { ".lua", ".luau" }.Contains(Path.GetExtension(fileName), StringComparer.OrdinalIgnoreCase))
                    continue;
                string destPath = Path.Combine(libDir, fileName);

                if (File.Exists(destPath))
                {
                    var res = MessageBox.Show($"'{fileName}' already exists. Overwrite?",
                        "Vexora", MessageBoxButtons.YesNoCancel, MessageBoxIcon.Question);
                    if (res == DialogResult.Cancel) return;
                    if (res == DialogResult.No) continue;
                }

                File.Copy(srcFile, destPath, true);
            }
            PopulateLibrary();
        }
    }

    private void ExportScript()
    {
        if (_libraryTree.SelectedNode?.Tag is not string filePath || !File.Exists(filePath)) return;

        string fileName = Path.GetFileName(filePath);
        using var dlg = new SaveFileDialog
        {
            Filter = "Lua/Luau files (*.lua;*.luau)|*.lua;*.luau|All files (*.*)|*.*",
            Title = "Export Script",
            FileName = fileName,
        };
        if (dlg.ShowDialog() == DialogResult.OK)
        {
            try
            {
                File.Copy(filePath, dlg.FileName, true);
            }
            catch (Exception ex)
            {
                MessageBox.Show($"Export failed: {ex.Message}", "Vexora",
                    MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
        }
    }
}

// Simple input dialog
public class InputDialog : Form
{
    public string Result = string.Empty;

    public InputDialog(string title, string prompt, string defaultValue = "")
    {
        Text = title;
        ClientSize = new Size(400, 148);
        AutoScaleDimensions = new SizeF(96, 96);
        AutoScaleMode = AutoScaleMode.Dpi;
        BackColor = Theme.Obsidian;
        StartPosition = FormStartPosition.CenterParent;
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = false;
        MinimizeBox = false;

        var label = new Label
        {
            Text = prompt,
            ForeColor = Theme.SoftSilver,
            Font = Theme.NavFont,
            AutoSize = false,
            Size = new Size(340, 40),
            Location = new Point(20, 20),
        };

        var textBox = new TextBox
        {
            Text = defaultValue,
            Font = Theme.EditorFont,
            BackColor = Theme.SurfaceHover,
            ForeColor = Theme.SoftSilver,
            BorderStyle = BorderStyle.FixedSingle,
            Size = new Size(340, 28),
            Location = new Point(20, 60),
        };

        var btnOk = new Button
        {
            Text = "OK",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.ElectricViolet,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(80, 30),
            Location = new Point(200, 100),
            DialogResult = DialogResult.OK,
        };

        var btnCancel = new Button
        {
            Text = "Cancel",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(80, 30),
            Location = new Point(290, 100),
            DialogResult = DialogResult.Cancel,
        };

        AcceptButton = btnOk;
        CancelButton = btnCancel;

        Controls.Add(label);
        Controls.Add(textBox);
        Controls.Add(btnOk);
        Controls.Add(btnCancel);

        btnOk.Click += (_, _) => { Result = textBox.Text; };
    }
}
