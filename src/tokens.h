// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// sRGB values from Papo's offline design reference (assets/tokens.css).
// Keep the layer, line and text roles distinct even when their Light values coincide.
namespace Papo {
struct Palette {
    const char *sidebar, *content, *pill, *hover;
    const char *lineSubtle, *lineStrong, *linePill;
    const char *primary, *secondary, *muted;
    const char *accent, *accentSoft, *accentOn, *link;
    const char *success, *warning, *danger;
};

inline constexpr Palette graphite{.sidebar = "#1a1d20",
                                  .content = "#1f2226",
                                  .pill = "#23272b",
                                  .hover = "#25282c",
                                  .lineSubtle = "#2d3135",
                                  .lineStrong = "#41454b",
                                  .linePill = "#393d43",
                                  .primary = "#eff0f2",
                                  .secondary = "#bcbec0",
                                  .muted = "#929497",
                                  .accent = "#499eff",
                                  .accentSoft = "#29394c",
                                  .accentOn = "#000000",
                                  .link = "#6eb3ff",
                                  .success = "#87c293",
                                  .warning = "#e3be80",
                                  .danger = "#e88f87"};
inline constexpr Palette light{.sidebar = "#f4f6f9",
                               .content = "#ffffff",
                               .pill = "#ffffff",
                               .hover = "#e9ebef",
                               .lineSubtle = "#e1e4e8",
                               .lineStrong = "#c7cbcf",
                               .linePill = "#dde0e3",
                               .primary = "#181a1b",
                               .secondary = "#46484b",
                               .muted = "#66696d",
                               .accent = "#1270d9",
                               .accentSoft = "#e4eefc",
                               .accentOn = "#ffffff",
                               .link = "#1c62b6",
                               .success = "#397247",
                               .warning = "#865725",
                               .danger = "#9f4d48"};

// D7 and D7d use a fixed dark stage even in Light.
inline constexpr auto stage = "#0c0d10";
inline constexpr int scrimAlpha = 140;
inline constexpr int xs = 2, sm = 4, md = 8, lg = 12, xl = 16, xxl = 20;
inline constexpr int controlRadius = 8, cardRadius = 10;
inline constexpr int title = 17, body = 14, control = 13, caption = 12;
inline constexpr int stageInset = 28, stripHeight = 56, timelineHeight = 108;
} // namespace Papo
