// Drawing helpers for the overlays' pictures, with Qt (UI thread): shapes, soft shadows, the paper
// grain, fonts, and moving emotes. Sintools Chat uses them, and so do Sintools' alerts.
#pragma once

#include <QColor>
#include <QFont>
#include <QImage>
#include <QPainterPath>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <memory>

namespace cp {
struct Img;
}

namespace ov {

// An emote (or alert picture) that moves: its frames, uploaded once and shared by every line that
// shows it.
struct Anim {
	QVector<QImage> frames;
	QVector<int> ends_ms; // when each frame ends within one loop
	int loop_ms = 0;
};
// One Anim per image and size, while anything holds it (UI thread).
std::shared_ptr<const Anim> anim_of(const QString &key, const cp::Img &img);

namespace kit {

// a rectangle with its own radius at each corner (CSS: top-left, top-right, bottom-right, bottom-left)
QPainterPath rrect(QRectF r, qreal tl, qreal tr, qreal br, qreal bl);
inline QPainterPath rrect(QRectF r, qreal rad)
{
	return rrect(r, rad, rad, rad, rad);
}
// three box blurs of an 8-bit mask: close to a gaussian of sigma ~ radius (CSS blur radius / 2)
void blur_mask(QImage &m, int sigma);
// a soft shadow of `path` (CSS box-shadow: offset, blur radius, color), the size of `size`
QImage shadow(const QPainterPath &path, QSize size, QPointF off, int blur, QColor c);
// CSS text-shadow for a layer: its own alpha, moved and blurred, under it
QImage with_text_shadow(const QImage &img, QPointF off, int blur, QColor c);
// only the shadow of a layer (to stack several under it)
QImage shadow_of(const QImage &img, QPointF off, int blur, QColor c);
QImage blank(int w, int h); // transparent, premultiplied
QFont font(const QStringList &families, qreal px, int weight = QFont::Normal, bool italic = false, qreal spacing = 0);
// the chips' and the strip's grain: a faint brown speckle
const QImage &grain();
// the seal's paper showing through its red: streaks
const QImage &blotch();
// OBS's colors (0xAABBGGRR) -> Qt
QColor obs_color(uint32_t c, bool alpha = true);

extern const QStringList BRUSH; // the paper look's names: a brush hand
extern const QStringList SERIF;
extern const QStringList UI;

// Registers the fonts in the plugin's data/fonts (module load), so the looks are the same on every PC.
void load_fonts();

} // namespace kit
} // namespace ov
