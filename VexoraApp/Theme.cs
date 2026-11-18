using System.Drawing;
using System.Drawing.Drawing2D;

namespace VexoraApp;

public static class Theme
{
    // ---------- Brand Colors (from design reference) ----------
    public static readonly Color Obsidian     = Color.FromArgb(11, 11, 16);   // #0B0B10
    public static readonly Color Graphite     = Color.FromArgb(26, 29, 36);   // #1A1D24
    public static readonly Color ElectricViolet = Color.FromArgb(138, 46, 255); // #8A2EFF
    public static readonly Color CyanGlow     = Color.FromArgb(0, 229, 255);  // #00E5FF
    public static readonly Color CyanAccent   = CyanGlow;                     // alias
    public static readonly Color SoftSilver   = Color.FromArgb(217, 222, 231); // #D9DEE7
    public static readonly Color MutedSilver  = Color.FromArgb(150, 160, 175); // #96A0AF
    public static readonly Color SurfaceHover = Color.FromArgb(34, 38, 48);    // #222630
    public static readonly Color SurfaceBorder = Color.FromArgb(45, 50, 62);   // #2D323E
    public static readonly Color ErrorRed     = Color.FromArgb(255, 80, 80);   // #FF5050
    public static readonly Color WarningAmber = Color.FromArgb(255, 190, 80);  // #FFBE50
    public static readonly Color SuccessGreen = Color.FromArgb(80, 255, 160);  // #50FFA0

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
