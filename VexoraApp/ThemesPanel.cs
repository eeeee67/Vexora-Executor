using System;
using System.Drawing;
using System.Windows.Forms;

namespace VexoraApp;

public class ThemesPanel : Panel
{
    public ThemesPanel()
    {
        BackColor = Theme.Graphite;
        Dock = DockStyle.Fill;
        AutoScroll = true;
        Padding = new Padding(20);
        BuildUI();
    }

    private void BuildUI()
    {
        var title = new Label
        {
            Text = "Themes",
            Font = Theme.TitleFont,
            ForeColor = Theme.ElectricViolet,
            AutoSize = false,
            Size = new Size(200, 32),
            Location = new Point(0, 0),
        };

        var desc = new Label
        {
            Text = "Select the Vexora color theme:",
            Font = Theme.SubtitleFont,
            ForeColor = Theme.MutedSilver,
            AutoSize = false,
            Size = new Size(300, 20),
            Location = new Point(0, 40),
        };

        var themes = new[]
        {
            ("Dark Neon", Theme.Obsidian, Theme.ElectricViolet, Theme.CyanGlow, "Default Vexora theme"),
            ("Midnight", Color.FromArgb(15, 15, 25), Color.FromArgb(100, 50, 200), Color.FromArgb(0, 200, 255), "Deep purple variant"),
            ("Obsidian Steel", Color.FromArgb(20, 20, 30), Color.FromArgb(150, 50, 255), Color.FromArgb(0, 255, 200), "Steel blue accent"),
        };

        int y = 80;
        foreach (var (name, bg, accent, glow, description) in themes)
        {
            var card = new Panel
            {
                Size = new Size(300, 100),
                Location = new Point(0, y),
                BackColor = bg,
            };

            var themeBorder = new Panel
            {
                Size = new Size(296, 96),
                Location = new Point(2, 2),
                BackColor = Color.Transparent,
            };
            themeBorder.Paint += (_, e) =>
            {
                e.Graphics.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
                using var pen = new Pen(accent, 2F);
                var path = Theme.CreateRoundedRectangle(themeBorder.ClientRectangle, 8);
                e.Graphics.DrawPath(pen, path);
            };
            card.Controls.Add(themeBorder);

            var nameLabel = new Label
            {
                Text = name,
                Font = Theme.NavFontBold,
                ForeColor = Theme.SoftSilver,
                AutoSize = false,
                Size = new Size(200, 24),
                Location = new Point(16, 12),
            };

            var descLabel = new Label
            {
                Text = description,
                Font = Theme.StatusFont,
                ForeColor = Theme.MutedSilver,
                AutoSize = false,
                Size = new Size(260, 16),
                Location = new Point(16, 40),
            };

            var accentBox = new Panel
            {
                Size = new Size(24, 24),
                Location = new Point(260, 38),
                BackColor = accent,
            };

            var btnSelect = new Button
            {
                Text = "Apply",
                FlatStyle = FlatStyle.Flat,
                ForeColor = Theme.SoftSilver,
                BackColor = accent,
                FlatAppearance = { BorderSize = 0 },
                Font = Theme.NavFont,
                Size = new Size(60, 28),
                Location = new Point(225, 68),
                Cursor = Cursors.Hand,
                Tag = name,
            };
            btnSelect.Click += (_, _) =>
            {
                MessageBox.Show($"Theme '{name}' applied.", "Vexora",
                    MessageBoxButtons.OK, MessageBoxIcon.Information);
            };

            card.Controls.Add(nameLabel);
            card.Controls.Add(descLabel);
            card.Controls.Add(accentBox);
            card.Controls.Add(btnSelect);
            card.Cursor = Cursors.Hand;

            Controls.Add(card);
            y += 110;
        }
    }
}
