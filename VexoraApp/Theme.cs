using System.Drawing;
using System.Drawing.Drawing2D;
using System.Windows.Forms;

namespace VexoraApp;

public sealed record ThemePalette(string Name, string Key, string Description,
    Color Obsidian, Color Graphite, Color SurfaceHover, Color SurfaceBorder,
    Color ElectricViolet, Color CyanGlow, Color SoftSilver, Color MutedSilver);

public static class Theme
{
    // ---------- Theme palettes ----------
    public static IReadOnlyList<ThemePalette> Palettes { get; } =
    [
        new("Dark Neon", "dark", "Default Vexora violet + cyan neon",
            Color.FromArgb(11, 11, 16), Color.FromArgb(26, 29, 36), Color.FromArgb(34, 38, 48),
            Color.FromArgb(45, 50, 62), Color.FromArgb(138, 46, 255), Color.FromArgb(0, 229, 255),
            Color.FromArgb(217, 222, 231), Color.FromArgb(150, 160, 175)),
        new("Midnight", "midnight", "Deep indigo workspace with electric blue glow",
            Color.FromArgb(8, 10, 22), Color.FromArgb(19, 20, 38), Color.FromArgb(29, 33, 56),
            Color.FromArgb(45, 51, 82), Color.FromArgb(112, 72, 255), Color.FromArgb(56, 189, 248),
            Color.FromArgb(220, 226, 242), Color.FromArgb(148, 158, 190)),
        new("Obsidian Steel", "steel", "Cold steel surfaces with mint signal accents",
            Color.FromArgb(12, 17, 22), Color.FromArgb(24, 31, 39), Color.FromArgb(34, 44, 55),
            Color.FromArgb(53, 67, 82), Color.FromArgb(0, 186, 166), Color.FromArgb(64, 232, 214),
            Color.FromArgb(214, 225, 232), Color.FromArgb(142, 159, 172)),
        new("Solar Flare", "solar", "Warm rose and amber accents over dark espresso",
            Color.FromArgb(17, 11, 16), Color.FromArgb(33, 24, 33), Color.FromArgb(46, 32, 43),
            Color.FromArgb(66, 48, 62), Color.FromArgb(255, 72, 126), Color.FromArgb(255, 184, 76),
            Color.FromArgb(236, 226, 230), Color.FromArgb(172, 153, 162)),
    ];

    public static event Action? ThemeChanged;
    public static string CurrentName { get; private set; } = Palettes[0].Name;
    public static string CurrentKey { get; private set; } = Palettes[0].Key;

    // ---------- Active palette colors ----------
    public static Color Obsidian { get; private set; } = Palettes[0].Obsidian;
    public static Color Graphite { get; private set; } = Palettes[0].Graphite;
    public static Color ElectricViolet { get; private set; } = Palettes[0].ElectricViolet;
    public static Color CyanGlow { get; private set; } = Palettes[0].CyanGlow;
    public static Color CyanAccent => CyanGlow;
    public static Color SoftSilver { get; private set; } = Palettes[0].SoftSilver;
    public static Color MutedSilver { get; private set; } = Palettes[0].MutedSilver;
    public static Color SurfaceHover { get; private set; } = Palettes[0].SurfaceHover;
    public static Color SurfaceBorder { get; private set; } = Palettes[0].SurfaceBorder;
    public static readonly Color ErrorRed     = Color.FromArgb(255, 80, 80);   // #FF5050
    public static readonly Color WarningAmber = Color.FromArgb(255, 190, 80);  // #FFBE50
    public static readonly Color SuccessGreen = Color.FromArgb(80, 255, 160);  // #50FFA0

    private static ThemePalette Snapshot() => new(CurrentName, CurrentKey, string.Empty,
        Obsidian, Graphite, SurfaceHover, SurfaceBorder, ElectricViolet, CyanGlow, SoftSilver, MutedSilver);

    public static void ApplyPreset(string? nameOrKey, bool recolor = true)
    {
        string wanted = string.IsNullOrWhiteSpace(nameOrKey) ? Palettes[0].Key : nameOrKey.Trim();
        var palette = Palettes.FirstOrDefault(item =>
            string.Equals(item.Key, wanted, StringComparison.OrdinalIgnoreCase) ||
            string.Equals(item.Name, wanted, StringComparison.OrdinalIgnoreCase));
        if (palette is null) palette = Palettes[0];
        var previous = Snapshot();
        bool changed = !string.Equals(CurrentKey, palette.Key, StringComparison.OrdinalIgnoreCase);
        CurrentName = palette.Name;
        CurrentKey = palette.Key;
        Obsidian = palette.Obsidian;
        Graphite = palette.Graphite;
        SurfaceHover = palette.SurfaceHover;
        SurfaceBorder = palette.SurfaceBorder;
        ElectricViolet = palette.ElectricViolet;
        CyanGlow = palette.CyanGlow;
        SoftSilver = palette.SoftSilver;
        MutedSilver = palette.MutedSilver;

        if (recolor && changed)
        {
            foreach (Form form in Application.OpenForms.Cast<Form>().ToArray())
                RecolorControl(form, previous, palette);
        }
        ThemeChanged?.Invoke();
    }

    private static void RecolorControl(Control control, ThemePalette previous, ThemePalette next)
    {
        if (control.Tag is string marker && marker.StartsWith("keep-", StringComparison.Ordinal))
            return;
        var map = new Dictionary<int, Color>
        {
            [previous.Obsidian.ToArgb()] = next.Obsidian,
            [previous.Graphite.ToArgb()] = next.Graphite,
            [previous.SurfaceHover.ToArgb()] = next.SurfaceHover,
            [previous.SurfaceBorder.ToArgb()] = next.SurfaceBorder,
            [previous.ElectricViolet.ToArgb()] = next.ElectricViolet,
            [previous.CyanGlow.ToArgb()] = next.CyanGlow,
            [previous.SoftSilver.ToArgb()] = next.SoftSilver,
            [previous.MutedSilver.ToArgb()] = next.MutedSilver,
        };
        // Controls that captured theme colors in custom-painted properties.
        if (control is GradientPanel gradient)
        {
            if (map.TryGetValue(gradient.StartColor.ToArgb(), out var start)) gradient.StartColor = start;
            if (map.TryGetValue(gradient.EndColor.ToArgb(), out var end)) gradient.EndColor = end;
            if (gradient.BorderColor != Color.Empty && map.TryGetValue(gradient.BorderColor.ToArgb(), out var border)) gradient.BorderColor = border;
        }
        if (control is NeonButton neon)
        {
            if (!neon.GradientStart.IsEmpty && map.TryGetValue(neon.GradientStart.ToArgb(), out var gradientStart)) neon.GradientStart = gradientStart;
            if (!neon.GradientEnd.IsEmpty && map.TryGetValue(neon.GradientEnd.ToArgb(), out var gradientEnd)) neon.GradientEnd = gradientEnd;
            if (!neon.OutlineColor.IsEmpty && map.TryGetValue(neon.OutlineColor.ToArgb(), out var outline)) neon.OutlineColor = outline;
        }
        if (control is MetricCard card && map.TryGetValue(card.Accent.ToArgb(), out var accent))
            card.Accent = accent;
        // Child controls first, then the control itself.
        foreach (Control child in control.Controls.Cast<Control>().ToArray())
            RecolorControl(child, previous, next);
        if (control.BackColor != Color.Transparent && map.TryGetValue(control.BackColor.ToArgb(), out var back))
            control.BackColor = back;
        if (map.TryGetValue(control.ForeColor.ToArgb(), out var fore))
            control.ForeColor = fore;
        control.Invalidate();
    }

    // ---------- Fonts ----------
    public static readonly Font TitleFont       = new Font("Segoe UI", 16F, FontStyle.Bold);
    public static readonly Font SubtitleFont    = new Font("Segoe UI", 9F, FontStyle.Regular);
    public static readonly Font NavFont         = new Font("Segoe UI", 10F, FontStyle.Regular);
    public static readonly Font NavFontBold     = new Font("Segoe UI", 10F, FontStyle.Bold);
    public static readonly Font EditorFont      = new Font("Consolas", 10F);
    public static readonly Font ConsoleFont     = new Font("Consolas", 9F);
    public static readonly Font StatusFont      = new Font("Segoe UI", 8.5F, FontStyle.Regular);
    public static readonly Font ButtonFont      = new Font("Segoe UI", 9F, FontStyle.Regular);
    public static readonly Font LogoFont        = new Font("Segoe UI", 20F, FontStyle.Bold);

    // ---------- Reusable Brushes ----------
    public static readonly Pen BorderPen = new Pen(SurfaceBorder, 1F);
    public static readonly SolidBrush ObsidianBrush = new SolidBrush(Obsidian);
    public static readonly SolidBrush GraphiteBrush = new SolidBrush(Graphite);
    public static readonly SolidBrush SurfaceHoverBrush = new SolidBrush(SurfaceHover);
    public static readonly SolidBrush ElectricVioletBrush = new SolidBrush(ElectricViolet);
    public static readonly SolidBrush CyanGlowBrush = new SolidBrush(CyanGlow);
    public static readonly SolidBrush SoftSilverBrush = new SolidBrush(SoftSilver);
    public static readonly SolidBrush MutedSilverBrush = new SolidBrush(MutedSilver);

    public static GraphicsPath CreateRoundedRectangle(Rectangle rect, int radius)
    {
        var path = new GraphicsPath();
        int diameter = radius * 2;
        path.AddArc(rect.Left, rect.Top, diameter, diameter, 180, 90);
        path.AddArc(rect.Right - diameter, rect.Top, diameter, diameter, 270, 90);
        path.AddArc(rect.Right - diameter, rect.Bottom - diameter, diameter, diameter, 0, 90);
        path.AddArc(rect.Left, rect.Bottom - diameter, diameter, diameter, 90, 90);
        path.CloseFigure();
        return path;
    }

    public static void DrawVLogo(Graphics g, Rectangle bounds, Color color1, Color color2, float penWidth = 4F)
    {
        g.SmoothingMode = SmoothingMode.AntiAlias;
        var path = new GraphicsPath();
        int cx = bounds.Left + bounds.Width / 2;
        int cy = bounds.Top + bounds.Height / 2;
        int w = bounds.Width - 8;
        int h = bounds.Height - 8;

        path.AddLine(cx - w / 2, cy + h / 2, cx, cy - h / 2);
        path.AddLine(cx, cy - h / 2, cx + w / 2, cy + h / 2);
        path.AddLine(cx + w / 2, cy + h / 2, cx + w / 2 - 6, cy + h / 2);
        path.AddLine(cx + w / 2 - 6, cy + h / 2, cx - 2, cy - 4);
        path.AddLine(cx - 2, cy - 4, cx - w / 2 + 6, cy + h / 2);
        path.CloseFigure();

        using var brush = new LinearGradientBrush(
            new Point(cx - w / 2, cy - h / 2),
            new Point(cx + w / 2, cy + h / 2),
            color1,
            color2);
        using var pen = new Pen(brush, penWidth);
        g.DrawPath(pen, path);

        using var innerPen = new Pen(Color.FromArgb(80, CyanGlow), 2F);
        g.DrawPath(innerPen, path);
    }
}
