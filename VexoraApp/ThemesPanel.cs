using System.Drawing.Drawing2D;

namespace VexoraApp;

public class ThemesPanel : Panel
{
    private readonly Label _status = new()
    {
        AutoSize = true, ForeColor = Theme.CyanGlow, Font = Theme.StatusFont,
        Text = "Select a palette to recolor the workspace.", Margin = new Padding(0, 8, 0, 10),
    };
    private readonly List<(ThemePalette Palette, NeonButton Button)> _applyButtons = new();
    private readonly FlowLayoutPanel _cards = new()
    {
        AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, WrapContents = true,
        BackColor = Color.Transparent,
    };

    public ThemesPanel()
    {
        BackColor = Theme.Obsidian;
        Dock = DockStyle.Fill;
        AutoScroll = true;
        DoubleBuffered = true;
        Padding = new Padding(20);
        BuildUI();
    }

    private void BuildUI()
    {
        var stack = new FlowLayoutPanel
        {
            Dock = DockStyle.Top, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            FlowDirection = FlowDirection.TopDown, WrapContents = false, BackColor = Color.Transparent,
        };
        var title = new Label
        {
            Text = "THEME STUDIO", Font = Theme.LogoFont, ForeColor = Theme.SoftSilver,
            AutoSize = true, BackColor = Color.Transparent, Margin = new Padding(0, 0, 0, 2),
        };
        var desc = new Label
        {
            Text = "Switch the palette for the whole workspace. The choice is saved with your settings.",
            Font = Theme.NavFont, ForeColor = Theme.MutedSilver, AutoSize = true,
            BackColor = Color.Transparent, Margin = new Padding(0, 0, 0, 2),
        };
        stack.Controls.Add(title);
        stack.Controls.Add(desc);
        stack.Controls.Add(_status);

        foreach (var palette in Theme.Palettes)
            _cards.Controls.Add(BuildCard(palette));
        stack.Controls.Add(_cards);
        Controls.Add(stack);
        SizeChanged += (_, _) => _cards.MaximumSize = new Size(Math.Max(320, ClientSize.Width - 52), 0);
    }

    private GradientPanel BuildCard(ThemePalette palette)
    {
        var card = new GradientPanel
        {
            Size = new Size(318, 154), Radius = 12, Tag = "keep-theme",
            StartColor = VexoraVisual.Blend(palette.Graphite, palette.ElectricViolet, 0.12f),
            EndColor = palette.Obsidian, BorderColor = VexoraVisual.Blend(palette.ElectricViolet, palette.CyanGlow, 0.35f),
            BorderWidth = 1.2f, Margin = new Padding(0, 0, 12, 12), Padding = new Padding(16),
        };
        card.Paint += (_, e) =>
        {
            var graphics = e.Graphics;
            graphics.SmoothingMode = SmoothingMode.AntiAlias;
            VexoraVisual.DrawGlow(graphics, new Point(card.Width - 30, 20), 90, palette.CyanGlow, 30);
            // Palette strip.
            int swatchY = 92;
            int swatchX = 16;
            foreach (var color in new[] { palette.Obsidian, palette.Graphite, palette.SurfaceHover,
                         palette.SurfaceBorder, palette.ElectricViolet, palette.CyanGlow })
            {
                using var swatch = VexoraVisual.Rounded(new RectangleF(swatchX, swatchY, 38, 16), 4f);
                using var brush = new SolidBrush(color);
                graphics.FillPath(brush, swatch);
                if (color.GetBrightness() < 0.12f)
                {
                    using var outline = new Pen(Color.FromArgb(90, palette.SoftSilver));
                    graphics.DrawPath(outline, swatch);
                }
                swatchX += 44;
            }
        };
        var name = new Label
        {
            Text = palette.Name.ToUpperInvariant(), AutoSize = true, Font = Theme.NavFontBold,
            ForeColor = palette.SoftSilver, BackColor = Color.Transparent, Location = new Point(16, 14),
        };
        var desc = new Label
        {
            Text = palette.Description, AutoSize = false, Font = Theme.StatusFont,
            ForeColor = palette.MutedSilver, BackColor = Color.Transparent,
            Location = new Point(16, 38), Size = new Size(286, 44),
        };
        bool active = string.Equals(Theme.CurrentKey, palette.Key, StringComparison.OrdinalIgnoreCase);
        var button = new NeonButton
        {
            Text = active ? "Active" : "Apply", AutoSize = false, Size = new Size(82, 30),
            Location = new Point(220, 116), Font = Theme.StatusFont, CornerRadius = 7,
            BackColor = palette.ElectricViolet, ForeColor = Color.White,
        };
        button.Click += (_, _) => Apply(palette);
        card.Controls.Add(name);
        card.Controls.Add(desc);
        card.Controls.Add(button);
        _applyButtons.Add((palette, button));
        return card;
    }

    private void Apply(ThemePalette palette)
    {
        Theme.ApplyPreset(palette.Key);
        foreach (var (candidate, button) in _applyButtons)
        {
            bool active = candidate.Key == palette.Key;
            button.Text = active ? "Active" : "Apply";
            button.Invalidate();
        }
        _status.Text = $"{palette.Name} applied — workspace recolored and saved.";
    }
}
