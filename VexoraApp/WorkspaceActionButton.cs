namespace VexoraApp;

internal sealed class WorkspaceActionButton : Button
{
    protected override void OnPaint(PaintEventArgs e)
    {
        if (Enabled)
        {
            base.OnPaint(e);
            return;
        }
        e.Graphics.Clear(Theme.SurfaceHover);
        TextRenderer.DrawText(e.Graphics, Text, Font, ClientRectangle, Theme.MutedSilver,
            TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
    }
}
