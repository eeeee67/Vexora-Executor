using System.ComponentModel;
using System.Drawing.Drawing2D;
using System.Drawing.Text;

namespace VexoraApp;

internal static class VexoraVisual
{
    public static Color Blend(Color first, Color second, float amount)
    {
        amount = Math.Clamp(amount, 0f, 1f);
        return Color.FromArgb(
            (int)(first.A + (second.A - first.A) * amount),
            (int)(first.R + (second.R - first.R) * amount),
            (int)(first.G + (second.G - first.G) * amount),
            (int)(first.B + (second.B - first.B) * amount));
    }

    public static GraphicsPath Rounded(RectangleF bounds, float radius)
    {
        var path = new GraphicsPath();
        float diameter = Math.Max(1f, radius * 2f);
        if (radius <= 0.5f)
        {
            path.AddRectangle(bounds);
            return path;
        }
        diameter = Math.Min(diameter, Math.Min(bounds.Width, bounds.Height));
        path.AddArc(bounds.Left, bounds.Top, diameter, diameter, 180, 90);
        path.AddArc(bounds.Right - diameter, bounds.Top, diameter, diameter, 270, 90);
        path.AddArc(bounds.Right - diameter, bounds.Bottom - diameter, diameter, diameter, 0, 90);
        path.AddArc(bounds.Left, bounds.Bottom - diameter, diameter, diameter, 90, 90);
        path.CloseFigure();
        return path;
    }

    public static void FillRounded(Graphics graphics, RectangleF bounds, float radius, Color first, Color second,
        LinearGradientMode mode = LinearGradientMode.Vertical)
    {
        if (bounds.Width < 1 || bounds.Height < 1) return;
        using var path = Rounded(bounds, radius);
        using var brush = new LinearGradientBrush(bounds, first, second, mode);
        graphics.FillPath(brush, path);
    }

    public static void DrawRoundedBorder(Graphics graphics, RectangleF bounds, float radius, Color color, float width = 1f)
    {
        if (bounds.Width < 1 || bounds.Height < 1) return;
        using var path = Rounded(bounds, radius);
        using var pen = new Pen(color, width);
        graphics.DrawPath(pen, path);
    }

    public static void DrawGlow(Graphics graphics, Point center, int radius, Color color, int alpha = 34)
    {
        if (radius <= 0) return;
        using var path = new GraphicsPath();
        path.AddEllipse(center.X - radius, center.Y - radius, radius * 2, radius * 2);
        using var brush = new PathGradientBrush(path)
        {
            CenterColor = Color.FromArgb(alpha, color),
            SurroundColors = [Color.FromArgb(0, color)],
        };
        graphics.FillPath(brush, path);
    }
}

internal class GradientPanel : Panel
{
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public Color StartColor { get; set; } = Theme.Graphite;
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public Color EndColor { get; set; } = Theme.Obsidian;
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public LinearGradientMode Mode { get; set; } = LinearGradientMode.Vertical;
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int Radius { get; set; } = 10;
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public Color BorderColor { get; set; } = Color.Empty;
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public float BorderWidth { get; set; } = 1f;
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Glow { get; set; }

    public GradientPanel()
    {
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint |
            ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw |
            ControlStyles.SupportsTransparentBackColor, true);
        BackColor = Theme.Obsidian;
    }

    protected override void OnPaintBackground(PaintEventArgs e)
    {
        e.Graphics.Clear(BackColor);
        e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
        var bounds = new RectangleF(0.5f, 0.5f, Math.Max(1, Width - 1f), Math.Max(1, Height - 1f));
        if (Glow)
        {
            using var shadow = VexoraVisual.Rounded(bounds, Radius);
            using var shadowPen = new Pen(Color.FromArgb(36, Theme.CyanGlow), 4f);
            e.Graphics.DrawPath(shadowPen, shadow);
        }
        VexoraVisual.FillRounded(e.Graphics, bounds, Radius, StartColor, EndColor, Mode);
        if (BorderColor != Color.Empty)
            VexoraVisual.DrawRoundedBorder(e.Graphics, bounds, Radius, BorderColor, BorderWidth);
    }
}

/// <summary>Rounded, gradient-filled button used for primary actions.</summary>
internal class NeonButton : Button
{
    private bool _hover;
    private bool _pressed;

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public Color GradientStart { get; set; } = Color.Empty;
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public Color GradientEnd { get; set; } = Color.Empty;
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public Color OutlineColor { get; set; } = Color.Empty;
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int CornerRadius { get; set; } = 7;

    public NeonButton()
    {
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint |
            ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        FlatStyle = FlatStyle.Flat;
        FlatAppearance.BorderSize = 0;
        UseVisualStyleBackColor = false;
        Cursor = Cursors.Hand;
    }

    protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
    protected override void OnMouseLeave(EventArgs e) { _hover = false; _pressed = false; Invalidate(); base.OnMouseLeave(e); }
    protected override void OnMouseDown(MouseEventArgs e) { _pressed = true; Invalidate(); base.OnMouseDown(e); }
    protected override void OnMouseUp(MouseEventArgs e) { _pressed = false; Invalidate(); base.OnMouseUp(e); }
    protected override void OnEnabledChanged(EventArgs e) { Invalidate(); base.OnEnabledChanged(e); }
    protected override void OnGotFocus(EventArgs e) { Invalidate(); base.OnGotFocus(e); }
    protected override void OnLostFocus(EventArgs e) { Invalidate(); base.OnLostFocus(e); }

    protected override void OnPaint(PaintEventArgs e)
    {
        var graphics = e.Graphics;
        graphics.SmoothingMode = SmoothingMode.AntiAlias;
        bool accent = BackColor.ToArgb() == Theme.ElectricViolet.ToArgb();
        Color start = GradientStart.IsEmpty ? BackColor : GradientStart;
        Color end = GradientEnd.IsEmpty
            ? (accent ? VexoraVisual.Blend(Theme.ElectricViolet, Theme.CyanGlow, 0.30f)
                : VexoraVisual.Blend(BackColor, Theme.CyanGlow, 0.08f))
            : GradientEnd;
        if (accent && GradientStart.IsEmpty)
            start = VexoraVisual.Blend(Theme.ElectricViolet, Color.Black, 0.04f);

        if (!Enabled)
        {
            start = Theme.SurfaceHover;
            end = VexoraVisual.Blend(Theme.SurfaceHover, Theme.Obsidian, 0.35f);
        }
        else if (_pressed)
        {
            start = VexoraVisual.Blend(start, Color.Black, 0.25f);
            end = VexoraVisual.Blend(end, Color.Black, 0.25f);
        }
        else if (_hover)
        {
            start = VexoraVisual.Blend(start, Color.White, 0.10f);
            end = VexoraVisual.Blend(end, Color.White, 0.14f);
        }

        var bounds = new RectangleF(0.5f, 0.5f, Math.Max(1, Width - 1f), Math.Max(1, Height - 1f));
        VexoraVisual.FillRounded(graphics, bounds, CornerRadius, start, end, LinearGradientMode.Vertical);

        Color outline = OutlineColor != Color.Empty
            ? OutlineColor
            : accent ? Color.FromArgb(130, 170, 255) : Theme.SurfaceBorder;
        if (!Enabled) outline = Theme.SurfaceHover;
        else if (_hover) outline = VexoraVisual.Blend(outline, Theme.CyanGlow, 0.35f);
        VexoraVisual.DrawRoundedBorder(graphics, bounds, CornerRadius, outline, Focused ? 1.6f : 1f);

        if (accent && Enabled && !_pressed)
        {
            using var glow = new Pen(Color.FromArgb(42, Theme.CyanGlow), 1f);
            VexoraVisual.DrawRoundedBorder(graphics, bounds, CornerRadius, glow.Color, 1f);
        }

        var textColor = Enabled ? ForeColor : Theme.MutedSilver;
        var flags = TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix;
        flags |= TextAlign switch
        {
            ContentAlignment.MiddleCenter or ContentAlignment.TopCenter or ContentAlignment.BottomCenter => TextFormatFlags.HorizontalCenter,
            ContentAlignment.MiddleRight or ContentAlignment.TopRight or ContentAlignment.BottomRight => TextFormatFlags.Right,
            _ => TextFormatFlags.Left,
        };
        var textRect = ClientRectangle;
        if (flags.HasFlag(TextFormatFlags.Left)) textRect.X += 12;
        if (flags.HasFlag(TextFormatFlags.Right)) textRect.Width -= 12;
        TextRenderer.DrawText(graphics, Text, Font, textRect, textColor, flags);
    }
}

/// <summary>Sidebar navigation button with a gradient active state and hover glow.</summary>
internal sealed class SidebarButton : Button
{
    private bool _hover;

    public SidebarButton()
    {
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint |
            ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        FlatStyle = FlatStyle.Flat;
        FlatAppearance.BorderSize = 0;
        UseVisualStyleBackColor = false;
    }

    protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
    protected override void OnMouseLeave(EventArgs e) { _hover = false; Invalidate(); base.OnMouseLeave(e); }
    protected override void OnPaint(PaintEventArgs e)
    {
        var graphics = e.Graphics;
        graphics.SmoothingMode = SmoothingMode.AntiAlias;
        bool active = BackColor.ToArgb() == Theme.ElectricViolet.ToArgb();
        var bounds = new RectangleF(2f, 2f, Math.Max(1, Width - 5f), Math.Max(1, Height - 4f));
        if (active)
        {
            using var glowPath = VexoraVisual.Rounded(bounds, 7f);
            using var glowPen = new Pen(Color.FromArgb(55, Theme.CyanGlow), 2.4f);
            graphics.DrawPath(glowPen, glowPath);
            VexoraVisual.FillRounded(graphics, bounds, 7f,
                VexoraVisual.Blend(Theme.ElectricViolet, Color.Black, 0.08f),
                VexoraVisual.Blend(Theme.ElectricViolet, Theme.CyanGlow, 0.38f),
                LinearGradientMode.Horizontal);
            using var accent = new SolidBrush(Theme.CyanGlow);
            graphics.FillRectangle(accent, 0, 6, Math.Max(2, DeviceDpi / 64), Height - 12);
        }
        else if (_hover)
        {
            VexoraVisual.FillRounded(graphics, bounds, 7f, Theme.SurfaceHover,
                VexoraVisual.Blend(Theme.SurfaceHover, Theme.ElectricViolet, 0.16f));
            VexoraVisual.DrawRoundedBorder(graphics, bounds, 7f, VexoraVisual.Blend(Theme.SurfaceBorder, Theme.CyanGlow, 0.25f));
        }

        var textColor = active ? Color.White : _hover ? Theme.SoftSilver : Theme.MutedSilver;
        bool centered = TextAlign == ContentAlignment.MiddleCenter;
        var flags = TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix |
            (centered ? TextFormatFlags.HorizontalCenter : TextFormatFlags.Left);
        var textRect = ClientRectangle;
        if (!centered) textRect.X += 4;
        TextRenderer.DrawText(graphics, Text, Font, textRect, textColor, flags);
    }
}

/// <summary>A minimal metric card with a painted header accent and transparent child labels.</summary>
internal sealed class MetricCard : GradientPanel
{
    private readonly string _title;
    private readonly string _accentText;
    private Color _accent;

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public Color Accent
    {
        get => _accent;
        set { _accent = value; Invalidate(); }
    }

    public MetricCard(string title, string accentText, Color accent)
    {
        _title = title;
        _accentText = accentText;
        _accent = accent;
        StartColor = Color.FromArgb(26, 29, 40);
        EndColor = Color.FromArgb(16, 18, 26);
        Radius = 11;
        BorderColor = Color.FromArgb(44, 51, 68);
        Padding = new Padding(16, 14, 16, 14);
        BackColor = Theme.Obsidian;
    }

    public void AddBody(Control control)
    {
        control.BackColor = Color.Transparent;
        Controls.Add(control);
    }

    protected override void OnPaintBackground(PaintEventArgs e)
    {
        base.OnPaintBackground(e);
        var graphics = e.Graphics;
        graphics.SmoothingMode = SmoothingMode.AntiAlias;
        using var accentBrush = new SolidBrush(_accent);
        if (Width > 4)
            graphics.FillRectangle(accentBrush, 1, 14, 3, Math.Max(1, Height - 28));
        using var titleFont = new Font(Theme.StatusFont, FontStyle.Bold);
        int titleTop = Math.Max(10, (int)Math.Round(12 * DeviceDpi / 96.0));
        var titleRect = new Rectangle(Padding.Left, titleTop, Math.Max(1, Width - Padding.Horizontal - 104), 18);
        TextRenderer.DrawText(graphics, _title, titleFont, titleRect, Theme.MutedSilver,
            TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPrefix);
        if (!string.IsNullOrEmpty(_accentText))
        {
            int badgeWidth = Math.Max(72, (int)Math.Round(88 * DeviceDpi / 96.0));
            var badgeRect = new Rectangle(Width - Padding.Right - badgeWidth, titleTop - 1, badgeWidth, 18);
            var badgeColor = VexoraVisual.Blend(_accent, Theme.Obsidian, 0.25f);
            VexoraVisual.FillRounded(graphics, badgeRect, 6f, badgeColor, badgeColor);
            TextRenderer.DrawText(graphics, _accentText, Theme.StatusFont, badgeRect, _accent,
                TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPrefix);
        }
    }
}
