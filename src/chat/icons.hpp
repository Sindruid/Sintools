// Icons Sintools' docks share (SVG, drawn by obs-shared's images::find("svg:...")).
#pragma once

namespace st::icons {

// Chat+'s and the Ads dock's settings gear (16 px, muted)
inline constexpr const char *GEAR_SVG =
	"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"#adadb8\" "
	"stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"round\"><path d=\"M12.22 2h-.44a2 2 0 0 0-2 2v.18a2 2 0 0 1-1 "
	"1.73l-.43.25a2 2 0 0 1-2 0l-.15-.08a2 2 0 0 0-2.73.73l-.22.38a2 2 0 0 0 .73 2.73l.15.1a2 2 0 0 1 1 1.72v.51a2 2 0 0 1-1 "
	"1.74l-.15.09a2 2 0 0 0-.73 2.73l.22.38a2 2 0 0 0 2.73.73l.15-.08a2 2 0 0 1 2 0l.43.25a2 2 0 0 1 1 1.73V20a2 2 0 0 0 2 2h.44a2 "
	"2 0 0 0 2-2v-.18a2 2 0 0 1 1-1.73l.43-.25a2 2 0 0 1 2 0l.15.08a2 2 0 0 0 2.73-.73l.22-.39a2 2 0 0 0-.73-2.73l-.15-.08a2 2 0 0 "
	"1-1-1.74v-.5a2 2 0 0 1 1-1.74l.15-.09a2 2 0 0 0 .73-2.73l-.22-.38a2 2 0 0 0-2.73-.73l-.15.08a2 2 0 0 1-2 0l-.43-.25a2 2 0 0 "
	"1-1-1.73V4a2 2 0 0 0-2-2z\"/><circle cx=\"12\" cy=\"12\" r=\"3\"/></svg>";

// The Activity dock's toolbar (16 px, muted, like the gear)
#define ST_ICON(body)                                                                                          \
	"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"none\" " \
	"stroke=\"#adadb8\" stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"round\">" body "</svg>"
inline constexpr const char *FILTER_SVG = ST_ICON("<path d=\"M22 3H2l8 9.46V19l4 2v-8.54z\"/>");
inline constexpr const char *CHECKS_SVG = ST_ICON("<path d=\"M18 6 7 17l-5-5\"/><path d=\"m22 10-7.5 7.5L13 16\"/>");
inline constexpr const char *PAUSE_SVG =
	ST_ICON("<rect x=\"14\" y=\"4\" width=\"4\" height=\"16\" rx=\"1\"/><rect x=\"6\" y=\"4\" width=\"4\" height=\"16\" rx=\"1\"/>");
#undef ST_ICON

// Twitch's, Kick's and YouTube's marks (Chat+'s, the Activity dock's)
inline constexpr const char *TWITCH_SVG =
	"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16\"><path fill=\"#a970ff\" d=\"M3 1 1.5 4v10H5v2h2l2-2h3l3-3V1zm10.5 "
	"9.3-2 2H8.3l-2 2v-2H4V2.5h9.5z\"/><path fill=\"#a970ff\" d=\"M10 4.5h1.5V9H10zm-3.5 0H8V9H6.5z\"/></svg>";
inline constexpr const char *KICK_SVG =
	"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16\"><rect width=\"16\" height=\"16\" rx=\"3\" fill=\"#53fc18\"/><path "
	"fill=\"#000\" d=\"M4 3h3v3h1V5h1V3h3v4h-1v1h-1v0h1v1h1v4H9v-2H8v-1H7v3H4z\"/></svg>";
inline constexpr const char *YOUTUBE_SVG =
	"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16\"><rect y=\"2.5\" width=\"16\" height=\"11\" rx=\"3.2\" "
	"fill=\"#ff0033\"/><path fill=\"#fff\" d=\"M6.5 5.4v5.2L10.8 8z\"/></svg>";
// A tip from another site (Streamlabs, Ko-fi, ...): a heart on a gold coin
inline constexpr const char *TIP_SVG =
	"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16\"><circle cx=\"8\" cy=\"8\" r=\"7.5\" fill=\"#e8a317\"/><path "
	"fill=\"#fff\" d=\"M8 12.3 4.5 9a2.2 2.2 0 0 1 3.5-2.7A2.2 2.2 0 0 1 11.5 9z\"/></svg>";

} // namespace st::icons
