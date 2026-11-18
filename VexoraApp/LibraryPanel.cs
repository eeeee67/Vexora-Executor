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
    private ComboBox _categoryFilter = null!;
    private CheckBox _favoritesOnly = null!;
    private Label _statusLabel = null!;

    public LibraryPanel()
    {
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

        _categoryFilter = new ComboBox
        {
            DropDownStyle = ComboBoxStyle.DropDownList,
            Font = Theme.NavFont,
            BackColor = Theme.SurfaceHover,
            ForeColor = Theme.SoftSilver,
            Size = new Size(120, 28),
            Location = new Point(220, 16),
        };
        _categoryFilter.Items.Add("All Categories");
        _categoryFilter.Items.Add("General");
        _categoryFilter.SelectedIndex = 0;
        _categoryFilter.SelectedIndexChanged += (_, _) => FilterLibrary();

        _favoritesOnly = new CheckBox
        {
            Text = "Favorites",
            Font = Theme.NavFont,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.Obsidian,
            Size = new Size(80, 24),
            Location = new Point(350, 19),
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
            Location = new Point(440, 16),
            Cursor = Cursors.Hand,
        };
        btnNew.Click += (_, _) => CreateNewScript();

        var btnImport = new Button
        {
            Text = "Import",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(70, 28),
            Location = new Point(520, 16),
            Cursor = Cursors.Hand,
        };
        btnImport.Click += (_, _) => ImportScript();

        var btnExport = new Button
        {
            Text = "Export",
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.SurfaceHover,
            FlatAppearance = { BorderSize = 0 },
            Font = Theme.NavFont,
            Size = new Size(70, 28),
            Location = new Point(600, 16),
            Cursor = Cursors.Hand,
        };
        btnExport.Click += (_, _) => ExportScript();

        toolbar.Controls.Add(_searchBox);
        toolbar.Controls.Add(_categoryFilter);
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
        btnRename.Click += (_, _) => RenameSelectedScript();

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
        btnDelete.Click += (_, _) => DeleteSelectedScript();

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
            Size = new Size(100, 20),
            Location = new Point(260, 10),
            TextAlign = ContentAlignment.MiddleLeft,
        };

        bottomPanel.Controls.Add(btnRename);
        bottomPanel.Controls.Add(btnDelete);
        bottomPanel.Controls.Add(btnRefresh);
        bottomPanel.Controls.Add(_statusLabel);

        _libraryTree.AfterSelect += (_, _) =>
        {
            bool hasSelection = _libraryTree.SelectedNode != null;
            btnRename.Enabled = hasSelection;
            btnDelete.Enabled = hasSelection;
        };

        Controls.Add(_libraryTree);
        Controls.Add(toolbar);
        Controls.Add(bottomPanel);
    }

    private void PopulateLibrary()
    {
        _libraryTree.Nodes.Clear();

        string appData = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        string libDir = Path.Combine(appData, "Vexora", "Scripts");
        Directory.CreateDirectory(libDir);

        var categories = new[]
        {
            ("General",  "•"),
            ("Combat",   "🗡"),
            ("Utility",  "🔧"),
            ("Visuals",  "👁"),
            ("Player",   "👤"),
            ("Misc",     "📦"),
        };

        int totalCount = 0;
        foreach (var (catName, catIcon) in categories)
        {
            var catNode = new TreeNode($"{catIcon}  {catName}")
            {
                ForeColor = Theme.ElectricViolet,
                NodeFont = Theme.NavFontBold,
            };

            string catDir = Path.Combine(libDir, catName);
            Directory.CreateDirectory(catDir);

            int catCount = 0;
            foreach (var file in Directory.GetFiles(catDir, "*.lua").Concat(Directory.GetFiles(catDir, "*.luau")).OrderBy(f => f))
            {
                string fileName = Path.GetFileName(file);
                var scriptNode = new TreeNode($"📄  {fileName}")
                {
                    ForeColor = Theme.SoftSilver,
                    NodeFont = Theme.NavFont,
                    Tag = file,
                };
                catNode.Nodes.Add(scriptNode);
                catCount++;
                totalCount++;
            }

            catNode.Text = $"{catIcon}  {catName}  ({catCount} scripts)";
            _libraryTree.Nodes.Add(catNode);
        }

        _libraryTree.ExpandAll();
        _statusLabel.Text = $"{totalCount} script{(totalCount != 1 ? "s" : "")}";
    }

    private void FilterLibrary()
    {
        string search = _searchBox.Text.ToLowerInvariant();
        string category = _categoryFilter.SelectedItem?.ToString() ?? "All Categories";

        _libraryTree.Nodes.Clear();

        string appData = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        string libDir = Path.Combine(appData, "Vexora", "Scripts");
        if (!Directory.Exists(libDir)) return;

        var categories = new[]
        {
            ("General",  "•"),
            ("Combat",   "🗡"),
            ("Utility",  "🔧"),
            ("Visuals",  "👁"),
            ("Player",   "👤"),
            ("Misc",     "📦"),
        };

        int totalCount = 0;
        foreach (var (catName, catIcon) in categories)
        {
            if (category != "All Categories" && catName != category)
                continue;

            var catNode = new TreeNode($"{catIcon}  {catName}")
            {
                ForeColor = Theme.ElectricViolet,
                NodeFont = Theme.NavFontBold,
            };

            string catDir = Path.Combine(libDir, catName);
            if (!Directory.Exists(catDir)) continue;

            int catCount = 0;
            foreach (var file in Directory.GetFiles(catDir, "*.lua").Concat(Directory.GetFiles(catDir, "*.luau")).OrderBy(f => f))
            {
                string fileName = Path.GetFileName(file);
                if (!string.IsNullOrEmpty(search) && !fileName.ToLowerInvariant().Contains(search))
                    continue;

                var scriptNode = new TreeNode($"📄  {fileName}")
                {
                    ForeColor = Theme.SoftSilver,
                    NodeFont = Theme.NavFont,
                    Tag = file,
                };
                catNode.Nodes.Add(scriptNode);
                catCount++;
                totalCount++;
            }

            if (catNode.Nodes.Count > 0)
            {
                catNode.Text = $"{catIcon}  {catName}  ({catCount} scripts)";
                _libraryTree.Nodes.Add(catNode);
            }
        }

        _libraryTree.ExpandAll();
        _statusLabel.Text = $"{totalCount} script{(totalCount != 1 ? "s" : "")}";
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

            string appData = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
            string libDir = Path.Combine(appData, "Vexora", "Scripts", "General");
            Directory.CreateDirectory(libDir);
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
            PopulateLibrary();
        }
    }

    private static bool IsValidScriptName(string name)
    {
        if (name is not "." and not ".." && name.IndexOfAny(Path.GetInvalidFileNameChars()) < 0)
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
            string appData = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
            string libDir = Path.Combine(appData, "Vexora", "Scripts", "General");
            Directory.CreateDirectory(libDir);

            foreach (string srcFile in dlg.FileNames)
            {
                string fileName = Path.GetFileName(srcFile);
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
        Size = new Size(400, 150);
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
