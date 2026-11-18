using System.Drawing.Drawing2D;

namespace VexoraApp;

internal sealed class DarkEditorTabs : TabControl
{
    public DarkEditorTabs()
    {
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint |
            ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        SelectedIndexChanged += (_, _) => Invalidate();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        e.Graphics.Clear(Theme.Graphite);
        using var border = new Pen(Theme.SurfaceBorder);
        using var accent = new Pen(Theme.CyanGlow, Math.Max(1, DeviceDpi / 64f));
        for (int index = 0; index < TabCount; ++index)
        {
            var bounds = GetTabRect(index);
            bounds.Inflate(-2, -2);
            if (bounds.Width < 12 || bounds.Height < 12) continue;
            bool active = index == SelectedIndex;
            using var outline = Theme.CreateRoundedRectangle(bounds, 5);
            using var fill = new LinearGradientBrush(bounds,
                active ? Color.FromArgb(63, 31, 100) : Theme.SurfaceHover,
                active ? Color.FromArgb(38, 25, 62) : Theme.Graphite,
                LinearGradientMode.Vertical);
            e.Graphics.FillPath(fill, outline);
            e.Graphics.DrawPath(border, outline);
            if (active)
                e.Graphics.DrawLine(accent, bounds.Left + 6, bounds.Bottom - 1, bounds.Right - 6, bounds.Bottom - 1);

            bounds.Inflate(-8, 0);
            TextRenderer.DrawText(e.Graphics, TabPages[index].Text, Theme.NavFont, bounds,
                active ? Theme.SoftSilver : Theme.MutedSilver,
                TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix);
        }
    }
}
