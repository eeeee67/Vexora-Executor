using System;
using System.Drawing;
using System.Windows.Forms;

namespace VexoraApp;

public class AboutPanel : Panel
{
    public AboutPanel()
    {
        BackColor = Theme.Graphite;
        Dock = DockStyle.Fill;
        Padding = new Padding(40);
        BuildUI();
    }

    private void BuildUI()
    {
        var logoBox = new Panel
        {
            Size = new Size(96, 96),
            Location = new Point(0, 0),
            BackColor = Theme.Obsidian,
        };
        logoBox.Paint += (_, e) => Theme.DrawVLogo(e.Graphics, logoBox.ClientRectangle, Theme.ElectricViolet, Theme.CyanGlow, 6F);

        var titleLabel = new Label
        {
            Text = "VEXORA",
            Font = new Font("Segoe UI", 24F, FontStyle.Bold),
            ForeColor = Theme.ElectricViolet,
            AutoSize = false,
            Size = new Size(200, 40),
            Location = new Point(106, 10),
        };

        var subtitleLabel = new Label
        {
            Text = "Precision. Velocity. Control.",
            Font = Theme.SubtitleFont,
            ForeColor = Theme.MutedSilver,
            AutoSize = false,
            Size = new Size(300, 20),
            Location = new Point(106, 52),
        };

        var versionLabel = new Label
        {
            Text = "Version 1.0.0",
            Font = Theme.NavFont,
            ForeColor = Theme.SoftSilver,
            AutoSize = false,
            Size = new Size(100, 20),
            Location = new Point(106, 76),
        };

        var descLabel = new Label
        {
            Text = "Vexora is a Windows desktop scripting and development application " +
                     "for Lua/Luau editing, validation, and authorized execution environments.\n\n" +
                     "Built with .NET 10 and Windows Forms.\n\n" +
                     "Brand colors: Obsidian, Graphite, Electric Violet, Cyan Glow, Soft Silver.",
            Font = Theme.NavFont,
            ForeColor = Theme.SoftSilver,
            AutoSize = false,
            Size = new Size(500, 120),
            Location = new Point(0, 120),
        };

        var featuresLabel = new Label
        {
            Text = "Features:\n" +
                   "• Tabbed Lua/Luau editor with syntax highlighting\n" +
                   "• Script library with categories and import/export\n" +
                   "• Timestamped console with export\n" +
                   "• Persistent settings\n" +
                   "• Custom dark theme with violet/cyan accents",
            Font = Theme.NavFont,
            ForeColor = Theme.MutedSilver,
            AutoSize = false,
            Size = new Size(500, 140),
            Location = new Point(0, 240),
        };

        var noticeLabel = new Label
        {
            Text = "For authorized development use only. " +
                   "Not for Roblox client injection or anti-cheat bypasses.",
            Font = Theme.StatusFont,
            ForeColor = Theme.WarningAmber,
            AutoSize = false,
            Size = new Size(500, 40),
            Location = new Point(0, 380),
        };

        Controls.Add(logoBox);
        Controls.Add(titleLabel);
        Controls.Add(subtitleLabel);
        Controls.Add(versionLabel);
        Controls.Add(descLabel);
        Controls.Add(featuresLabel);
        Controls.Add(noticeLabel);
    }
}
