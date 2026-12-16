// Drawing Sintools' alerts, once each, with Qt on OBS's UI thread. What comes out is premultiplied
// ARGB, which the graphics thread uploads as is (GS_BGRA) and draws with premultiplied blending.
// The chat's drawing is the shared engine's (obs-shared/sintools-chat/chat-paint.cpp).
#pragma once

#include "kit.hpp" // (ov::Anim)

#include <QColor>
#include <QHash>
#include <QImage>
#include <QString>
#include <QVector>

#include <memory>
#include <vector>

namespace ov {

// ------------------------------------------------------------------ alerts

struct AlertText {
	QString seal; // SUB, GIFT, ... (paper)
	QString name;
	std::vector<std::pair<QString, bool>> what; // the line under the name: text, bold
	QString msg;
};

// How an alert looks: the look (Paper or Onyx) and what the settings page changes about it.
struct AlertStyle {
	bool onyx = false;
	QColor accent, text, bg; // bg: Paper's strip (Onyx has a scrim instead)
	int scrim = 100;         // Onyx: the scrim's strength, %
	double scale = 1;        // everything's size
	int halign = 1, valign = 0; // 0 left/top, 1 center/middle, 2 right/bottom
	QString font;            // the name's font ("" = the look's own)
	bool operator==(const AlertStyle &o) const
	{
		return onyx == o.onyx && accent == o.accent && text == o.text && bg == o.bg && scrim == o.scrim &&
		       scale == o.scale && halign == o.halign && valign == o.valign && font == o.font;
	}
	bool operator!=(const AlertStyle &o) const { return !(*this == o); }
};
AlertStyle default_alert_style(bool onyx);

struct AlertLayer {
	enum Kind { Seal, Strip, Scrim, Name, Rule, What, Msg, Image };
	Kind kind;
	QImage img;        // (Image: its first frame)
	int x = 0, y = 0;  // where img goes in the source
	// Strip: the box inside img (without its shadow), for the wipe
	int bx = 0, bw = 0;
	std::shared_ptr<const Anim> anim; // Image: every frame, already at the size drawn
};
struct AlertCard {
	bool onyx = false;
	std::vector<AlertLayer> layers;
};
// `image`: a picture or GIF shown with the alert (null: none). `w`, `h`: the source's size.
std::shared_ptr<AlertCard> paint_alert(const AlertText &a, const AlertStyle &st, int w, int h,
				       const std::shared_ptr<const Anim> &image = nullptr);
// The alert as it looks once it has come in, as one picture the size of the source (the settings
// page's preview).
QImage alert_still(const AlertCard &card, int w, int h);
// A picture or an animated GIF from a file, scaled to fit `max_w` x `max_h` (null: unreadable).
// A video (is_video_file) gives load_alert_video's still.
std::shared_ptr<const Anim> load_alert_image(const QString &path, int max_w, int max_h);

// Videos as an alert's picture: WebM (with or without transparency) and MP4. OBS's own Media Source
// plays them (alert-source.cpp); here only their size and length are read, from the file's header.
struct VideoInfo {
	int w = 0, h = 0; // its picture's size
	int ms = 0;       // how long it is (0: unknown)
};
bool probe_video(const QByteArray &bytes, VideoInfo &out); // false: not a WebM or MP4 with a picture
bool is_video_file(const QString &path);                    // .webm or .mp4
// A video's place on the card: one frame of its size, fitted like a picture. `still`: a dark box
// with a play sign (the settings page's preview); else clear (the video is drawn over it).
std::shared_ptr<const Anim> load_alert_video(const QString &path, int max_w, int max_h, bool still, VideoInfo *info = nullptr);

} // namespace ov
