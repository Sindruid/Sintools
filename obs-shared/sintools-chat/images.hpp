// Chat+'s images: emotes, badges, avatars. Downloaded and decoded on a worker thread, scaled to the
// size they're drawn at (frames of animated ones too), and kept within a memory budget: what
// wasn't drawn for the longest goes first, and loads again if it's needed again.
//
// Animated images all run on one clock, so the same emote moves in step everywhere and the view
// only needs to know when the next frame is due.
#pragma once

#include <QImage>
#include <QString>
#include <QVector>

#include <functional>

namespace cp {

struct Img {
	QVector<QImage> frames;  // scaled to the height asked for (times the screen's scale)
	QVector<int> ends_ms;    // animated: when each frame ends, within one loop
	int loop_ms = 0;         // 0: still
	qreal dpr = 1;
	bool failed = false;
	QSize size() const; // as drawn (device-independent pixels)
	const QImage &frame(qint64 now_ms) const;
	int next_change(qint64 now_ms) const; // ms until the frame changes (-1: never)
};

namespace images {

// The image for `url` drawn `h` pixels high, or nullptr while it loads (loading starts). `url` may
// be "svg:" + the SVG itself, decoded at once.
const Img *find(const QString &url, int h, qreal dpr);
qint64 clock_ms(); // the animation clock
// Something finished loading (UI thread): what's drawn may change size.
void on_loaded(std::function<void()> fn);
void clear(); // drops everything (OBS is closing)
size_t bytes(); // decoded bytes kept now

} // namespace images
} // namespace cp
