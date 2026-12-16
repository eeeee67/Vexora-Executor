using System;
using System.Collections.Generic;
using System.IO;
using System.Text.Json;

namespace VexoraApp;

public class AppSettings
{
    public int EditorFontSize { get; set; } = 10;
    public bool WordWrap { get; set; } = false;
    public bool ShowLineNumbers { get; set; } = true;
    public int DraftIntervalSeconds { get; set; } = 2;
    public int RetainedOutputMessages { get; set; } = 2000;
    public bool FollowOutput { get; set; } = true;
    public bool AutoSave { get; set; } = false;
    public string ScriptLibraryLocation { get; set; } = string.Empty;
    public bool ConsoleVisible { get; set; } = true;
    public double WindowWidth { get; set; } = 1200;
    public double WindowHeight { get; set; } = 800;
    public string Theme { get; set; } = "dark";
    public string EditorFontFamily { get; set; } = "Consolas";
    public bool LightEditor { get; set; }
    public bool CyanActions { get; set; }
    public bool OutputTimestamps { get; set; } = true;
    public int OutputHeight { get; set; } = 142;
    public List<string> RecentDocuments { get; set; } = new();
    public List<string> LibraryFavorites { get; set; } = new();
    public Dictionary<string, string> LibraryTags { get; set; } = new(StringComparer.OrdinalIgnoreCase);
    public bool RunWithF6 { get; set; }
    public int ExecutionTimeoutSeconds { get; set; } = 8;
}

public class SettingsManager
{
    private readonly string _settingsPath;

    public SettingsManager(string? settingsPath = null)
    {
        _settingsPath = settingsPath ?? Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Vexora", "settings.json");
    }

    public AppSettings Settings { get; set; } = new();
    public string? LastError { get; private set; }

    public void Load()
    {
        LastError = null;
        try
        {
            if (File.Exists(_settingsPath))
            {
                string json = File.ReadAllText(_settingsPath);
                var loaded = JsonSerializer.Deserialize<AppSettings>(json);
                if (loaded != null)
                {
                    loaded.RecentDocuments ??= new();
                    loaded.LibraryFavorites ??= new();
                    loaded.LibraryTags ??= new(StringComparer.OrdinalIgnoreCase);
                    loaded.EditorFontFamily = string.IsNullOrWhiteSpace(loaded.EditorFontFamily) ? "Consolas" : loaded.EditorFontFamily;
                    Settings = loaded;
                    return;
                }
            }
            Settings = new AppSettings();
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException)
        {
            LastError = $"Settings could not be read: {error.Message}";
            try
            {
                if (File.Exists(_settingsPath))
                    File.Copy(_settingsPath, _settingsPath + ".corrupt", overwrite: true);
            }
            catch (Exception copyError) when (copyError is IOException or UnauthorizedAccessException) { }
            Settings = new AppSettings();
        }
    }

    public bool Save()
    {
        try
        {
            string? dir = Path.GetDirectoryName(_settingsPath);
            if (!string.IsNullOrEmpty(dir))
                Directory.CreateDirectory(dir);

            string json = JsonSerializer.Serialize(Settings, new JsonSerializerOptions
            {
                WriteIndented = true,
            });
            DraftJournal.ReplaceFile(_settingsPath, System.Text.Encoding.UTF8.GetBytes(json));
            LastError = null;
            return true;
        }
        catch (Exception ex)
        {
            LastError = $"Settings could not be saved: {ex.Message}";
            return false;
        }
    }
}
