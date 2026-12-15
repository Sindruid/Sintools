#include "images.hpp"
#include "async.hpp"
#include "util.hpp"

#include <QBuffer>
#include <QElapsedTimer>
#include <QHash>
#include <QImageReader>
#include <QTimer>

#include <algorithm>
#include <memory>

namespace cp {

QSize Img::size() const
{
	if (frames.isEmpty())
		return {};
	return QSize(qRound(frames[0].width() / dpr), qRound(frames[0].height() / dpr));
}

const QImage &Img::frame(qint64 now) const
{
	static const QImage none;
	if (frames.isEmpty())
		return none;
	if (loop_ms <= 0 || frames.size() < 2)
		return frames[0];
	int t = (int)(now % loop_ms);
	int i = (int)(std::upper_bound(ends_ms.begin(), ends_ms.end(), t) - ends_ms.begin());
	return frames[std::min(i, (int)frames.size() - 1)];
}

int Img::next_change(qint64 now) const
{
	if (loop_ms <= 0 || frames.size() < 2)
		return -1;
	int t = (int)(now % loop_ms);
	auto it = std::upper_bound(ends_ms.begin(), ends_ms.end(), t);
	return it == ends_ms.end() ? loop_ms - t : *it - t;
}

namespace images {

namespace {

const size_t BUDGET = 48u << 20;        // decoded bytes kept, all images together
const size_t ONE_MAX = 6u << 20;        // one animated image at most (more frames are dropped)
const int FRAMES_MAX = 240;

struct Entry {
	Img img;
	bool loading = false;
	qint64 used = 0; // the clock when it was last asked for
	size_t bytes = 0;
	qint64 retry_at = 0;
};

QHash<QString, std::shared_ptr<Entry>> cache; // url + "@" + height * dpr
size_t total = 0;
std::vector<std::function<void()>> listeners;
QTimer *notify = nullptr; // coalesces "loaded" into one call per moment

QElapsedTimer &clk()
{
	static QElapsedTimer t;
	if (!t.isValid())
		t.start();
	return t;
}

size_t bytes_of(const Img &i)
{
	size_t b = 0;
	for (auto &f : i.frames)
		b += (size_t)f.sizeInBytes();
	return b;
}

// decodes on a worker thread: every frame, scaled to `px` high
Img decode(const QByteArray &data, int px, qreal dpr, const char *format = nullptr)
{
	Img out;
	out.dpr = dpr;
	QBuffer buf;
	buf.setData(data);
	buf.open(QIODevice::ReadOnly);
	QImageReader r(&buf, format);
	r.setDecideFormatFromContent(true);
	r.setAllocationLimit(64); // MB for one frame at full size: a huge picture is refused, not decoded
	if (data.size() > (24 << 20)) { // (no emote or badge is near this)
		out.failed = true;
		return out;
	}
	QSize full = r.size();
	if (full.isValid() && full.height() > 0) {
		// read at the size drawn (SVG renders at it; the others scale after)
		if (format && QByteArray(format) == "svg")
			r.setScaledSize(QSize(qMax(1, full.width() * px / full.height()), px));
	}
	size_t kept = 0;
	int t = 0;
	for (int i = 0; i < FRAMES_MAX; i++) {
		QImage f = r.read();
		if (f.isNull())
			break;
		int delay = r.nextImageDelay();
		if (f.height() != px && f.height() > 0)
			f = f.scaled(qMax(1, qRound((double)f.width() * px / f.height())), px, Qt::IgnoreAspectRatio,
				     Qt::SmoothTransformation);
		f = f.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		f.setDevicePixelRatio(dpr);
		if (kept + (size_t)f.sizeInBytes() > ONE_MAX && !out.frames.isEmpty()) {
			// too big to keep whole: the last frame kept stays up longer
			t += std::max(20, delay);
			out.ends_ms.back() = t;
			continue;
		}
		kept += (size_t)f.sizeInBytes();
		t += delay <= 10 ? 100 : delay; // (browsers treat 0-10 ms as 100 ms too)
		out.frames.push_back(f);
		out.ends_ms.push_back(t);
		if (!r.supportsAnimation() || r.imageCount() == 1)
			break;
	}
	if (out.frames.size() > 1)
		out.loop_ms = t;
	else
		out.ends_ms.clear();
	out.failed = out.frames.isEmpty();
	return out;
}

void evict()
{
	if (total <= BUDGET)
		return;
	std::vector<std::pair<qint64, QString>> order;
	for (auto it = cache.begin(); it != cache.end(); ++it)
		if (!it.value()->loading && it.value()->bytes)
			order.push_back({it.value()->used, it.key()});
	std::sort(order.begin(), order.end());
	qint64 now = clk().elapsed();
	for (auto &o : order) {
		if (total <= BUDGET * 3 / 4)
			break;
		if (now - o.first < 2000)
			break; // (drawn just now: keep it, over budget or not)
		auto e = cache.value(o.second);
		total -= e->bytes;
		cache.remove(o.second);
	}
}

void loaded()
{
	if (!notify) {
		notify = new QTimer();
		notify->setSingleShot(true);
		notify->setInterval(30);
		QObject::connect(notify, &QTimer::timeout, [] {
			for (auto &fn : listeners)
				fn();
		});
	}
	if (!notify->isActive())
		notify->start();
}

} // namespace

qint64 clock_ms()
{
	return clk().elapsed();
}

const Img *find(const QString &url, int h, qreal dpr)
{
	if (url.isEmpty() || h <= 0)
		return nullptr;
	int px = std::max(1, qRound(h * dpr));
	QString key = url + "@" + QString::number(px);
	auto e = cache.value(key);
	qint64 now = clk().elapsed();
	if (e) {
		e->used = now;
		if (e->loading)
			return nullptr;
		if (e->img.failed) {
			if (now < e->retry_at)
				return &e->img;
			cache.remove(key); // try once more
		} else {
			return &e->img;
		}
	}
	e = std::make_shared<Entry>();
	e->used = now;
	if (url.startsWith("svg:")) {
		e->img = decode(url.mid(4).toUtf8(), px, dpr, "svg");
		e->bytes = bytes_of(e->img);
		total += e->bytes;
		cache.insert(key, e);
		return &e->img;
	}
	e->loading = true;
	cache.insert(key, e);
	std::string u = url.toStdString();
	run_bg(Pool::Images, [u, px, dpr, key, e] {
		auto r = st::http("GET", u, {}, "", 20, cancel_flag());
		Img img;
		if (r.ok())
			img = decode(QByteArray::fromStdString(r.body), px, dpr);
		else
			img.failed = true;
		post_ui([img = std::move(img), key, e]() mutable {
			if (cache.value(key) != e)
				return; // (dropped meanwhile)
			e->img = std::move(img);
			e->loading = false;
			if (e->img.failed)
				e->retry_at = clk().elapsed() + 5 * 60 * 1000;
			e->bytes = bytes_of(e->img);
			total += e->bytes;
			evict();
			loaded();
		});
	});
	return nullptr;
}

void on_loaded(std::function<void()> fn)
{
	listeners.push_back(std::move(fn));
}

void clear()
{
	cache.clear();
	total = 0;
	listeners.clear();
	delete notify;
	notify = nullptr;
}

size_t bytes()
{
	return total;
}

} // namespace images
} // namespace cp
