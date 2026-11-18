using System;
using System.Collections.Generic;
using System.IO;
using System.Text.Json;

namespace VexoraApp;

public class AppSettings
{
    public int EditorFontSize { get; set; } = 10;
    public bool WordWrap { get; set; } = false;
    public bool AutoSave { get; set; } = false;
    public string ScriptLibraryLocation { get; set; } = string.Empty;
    public bool ConsoleVisible { get; set; } = true;
    public double WindowWidth { get; set; } = 1200;
    public double WindowHeight { get; set; } = 800;
    public string Theme { get; set; } = "dark";
}

public class SettingsManager
{
    private static readonly string _settingsPath = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
        "Vexora", "settings.json");

    public AppSettings Settings { get; set; } = new();

    public void Load()
    {
        try
        {
            if (File.Exists(_settingsPath))
            {
                string json = File.ReadAllText(_settingsPath);
                var loaded = JsonSerializer.Deserialize<AppSettings>(json);
                if (loaded != null)
                    Settings = loaded;
            }
        }
        catch
        {
            // If settings are corrupt, use defaults
            Settings = new AppSettings();
        }
    }

    public void Save()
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
            File.WriteAllText(_settingsPath, json);
        }
        catch (Exception ex)
        {
            // Silently fail - settings persistence is best-effort
            Console.WriteLine($"Failed to save settings: {ex.Message}");
        }
    }
}
