// The Goals dock (see dock.hpp).
#include "dock.hpp"
#include "goals.hpp"
#include "settings.hpp"

#include <QDoubleValidator>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>
#include <map>

namespace goals {

namespace {

// The goal's bar, small: its colours, its fill, each platform's share when it's split
class MiniBar : public QWidget {
public:
	QString id;
	explicit MiniBar(QWidget *parent) : QWidget(parent) { setFixedHeight(6); }

protected:
	void paintEvent(QPaintEvent *) override
	{
		auto g = goal(id);
		if (!g)
			return;
		State s = state(id);
		View v = view_of(*g, s, test_offset(id));
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		QRectF r = QRectF(rect());
		const double rad = 0; // (square, like the rest of Sintools)
		QColor tr = palette().color(QPalette::WindowText);
		tr.setAlphaF(0.14f);
		p.setPen(Qt::NoPen);
		p.setBrush(tr);
		p.drawRoundedRect(r, rad, rad);
		if (v.frac <= 0)
			return;
		QPainterPath clip;
		clip.addRoundedRect(QRectF(r.x(), r.y(), std::max(r.width() * v.frac, r.height()), r.height()), rad, rad);
		p.setClipPath(clip);
		if (g->split) {
			double at = r.x();
			for (int pf = 0; pf < PF_COUNT; pf++) {
				double end = r.x() + r.width() * v.ends[pf];
				if (end > at)
					p.fillRect(QRectF(at, r.y(), end - at + 0.5, r.height()), g->pf_c[pf]);
				at = std::max(at, end);
			}
		} else {
			QLinearGradient gr(r.topLeft(), r.topRight());
			gr.setColorAt(0, g->fill);
			gr.setColorAt(1, g->gradient ? g->fill2 : g->fill);
			p.fillRect(r, gr);
		}
		p.setClipping(false);
		QColor tk = palette().color(QPalette::Window);
		for (double t : v.ticks) {
			p.setPen(QPen(tk, 1.2));
			double x = r.x() + r.width() * t;
			p.drawLine(QPointF(x, r.top() + 1), QPointF(x, r.bottom() - 1));
		}
	}
};

QToolButton *small_btn(QWidget *parent, const QString &text, const QString &tip)
{
	auto *b = new QToolButton(parent);
	b->setText(text);
	b->setToolTip(tip);
	b->setFocusPolicy(Qt::NoFocus);
	b->setAutoRaise(true);
	b->setMinimumWidth(26);
	return b;
}

struct Row {
	QWidget *w = nullptr;
	QLabel *name = nullptr, *value = nullptr;
	MiniBar *bar = nullptr;
	QLineEdit *amount = nullptr;
};

} // namespace

struct Dock::Impl {
	Dock *self;
	QWidget *list = nullptr;
	QVBoxLayout *rows_l = nullptr;
	QLabel *empty = nullptr;
	std::map<QString, Row> rows;
	std::shared_ptr<Listener> listener;

	void build()
	{
		self->setObjectName("sintoolsGoals");
		auto *v = new QVBoxLayout(self);
		v->setContentsMargins(0, 0, 0, 0);
		v->setSpacing(0);
		auto *bar = new QWidget(self);
		auto *h = new QHBoxLayout(bar);
		h->setContentsMargins(6, 4, 4, 4);
		auto *title = new QLabel("Goals", bar);
		QFont tf = title->font();
		tf.setBold(true);
		title->setFont(tf);
		auto *add_b = small_btn(bar, "+ New", "Make a goal (on the settings page)");
		auto *gear = small_btn(bar, QString::fromUtf8("\xE2\x9A\x99"), "Goal settings");
		QObject::connect(add_b, &QToolButton::clicked, [] { st::open_settings("goals"); });
		QObject::connect(gear, &QToolButton::clicked, [] { st::open_settings("goals"); });
		h->addWidget(title, 1);
		h->addWidget(add_b);
		h->addWidget(gear);
		v->addWidget(bar);

		auto *scroll = new QScrollArea(self);
		scroll->setWidgetResizable(true);
		scroll->setFrameShape(QFrame::NoFrame);
		list = new QWidget(scroll);
		rows_l = new QVBoxLayout(list);
		rows_l->setContentsMargins(6, 2, 6, 6);
		rows_l->setSpacing(10);
		empty = new QLabel("No goals yet. Click + New, or add a Sintools Goal source to a scene.", list);
		empty->setWordWrap(true);
		empty->setEnabled(false);
		rows_l->addWidget(empty);
		rows_l->addStretch(1);
		scroll->setWidget(list);
		v->addWidget(scroll, 1);

		listener = std::make_shared<Listener>();
		listener->on_change = [this](const Change &c) {
			if (c.gone)
				return; // (the list hook rebuilds)
			auto it = rows.find(c.id);
			if (it == rows.end())
				rebuild();
			else
				refresh(it->first, it->second);
		};
		listen(listener);
		set_list_hook([this] { rebuild(); });
		rebuild();
	}

	void refresh(const QString &id, Row &r)
	{
		auto g = goal(id);
		if (!g)
			return;
		State s = state(id);
		View v = view_of(*g, s, test_offset(id));
		r.name->setText(g->name);
		QString val = fmt(*g, v.value) + " / " + fmt(*g, v.target);
		if (v.laps > 0)
			val += QString::fromUtf8("  \xC3\x97") + QString::number(v.laps);
		r.value->setText(val);
		QString tip;
		for (int pf = 0; pf < PF_COUNT; pf++)
			if (std::fabs(s.part[pf]) > 1e-9)
				tip += (tip.isEmpty() ? "" : "\n") + pf_name(pf) + ": " + fmt(*g, s.part[pf]);
		if (!s.last_name.isEmpty())
			tip += (tip.isEmpty() ? "" : "\n") + QString("Last: ") + s.last_name + " (" + fmt(*g, s.last_amount) + ")";
		r.value->setToolTip(tip);
		r.bar->setToolTip(tip);
		r.bar->update();
	}

	void rebuild()
	{
		for (auto &[id, r] : rows)
			delete r.w;
		rows.clear();
		auto all = list_goals();
		empty->setVisible(all.empty());
		int at = 1;
		for (const Goal &g : all) {
			Row r = make_row(g.id);
			rows_l->insertWidget(at++, r.w);
			refresh(g.id, r);
			rows[g.id] = r;
		}
	}

	static std::vector<Goal> list_goals() { return goals::list(); }

	Row make_row(const QString &id)
	{
		Row r;
		r.w = new QWidget(list);
		auto *v = new QVBoxLayout(r.w);
		v->setContentsMargins(0, 0, 0, 0);
		v->setSpacing(4);
		auto *top = new QHBoxLayout();
		r.name = new QLabel(r.w);
		QFont nf = r.name->font();
		nf.setBold(true);
		r.name->setFont(nf);
		r.value = new QLabel(r.w);
		r.value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		top->addWidget(r.name, 1);
		top->addWidget(r.value);
		v->addLayout(top);
		r.bar = new MiniBar(r.w);
		r.bar->id = id;
		v->addWidget(r.bar);

		auto *ctl = new QHBoxLayout();
		ctl->setSpacing(4);
		auto *minus = small_btn(r.w, QString::fromUtf8("\xE2\x88\x92"), "Take one step off");
		auto *plus = small_btn(r.w, "+", "Add one step");
		r.amount = new QLineEdit(r.w);
		r.amount->setPlaceholderText("Amount");
		r.amount->setValidator(new QDoubleValidator(-1e12, 1e12, 2, r.amount));
		r.amount->setMaximumWidth(90);
		r.amount->setToolTip("Add any amount, say a tip that came some other way (minus takes it off)");
		auto *add_b = new QPushButton("Add", r.w);
		add_b->setFocusPolicy(Qt::NoFocus);
		auto *more = small_btn(r.w, QString::fromUtf8("\xE2\x8B\xAF"), "More");
		ctl->addWidget(minus);
		ctl->addWidget(plus);
		ctl->addStretch(1);
		ctl->addWidget(r.amount);
		ctl->addWidget(add_b);
		ctl->addWidget(more);
		v->addLayout(ctl);

		QObject::connect(minus, &QToolButton::clicked, [id] {
			if (auto g = goal(id))
				add(id, -g->step);
		});
		QObject::connect(plus, &QToolButton::clicked, [id] {
			if (auto g = goal(id))
				add(id, g->step);
		});
		QLineEdit *amount = r.amount;
		auto commit = [id, amount] {
			QString t = amount->text().trimmed();
			t.replace(',', '.');
			bool ok = false;
			double n = t.toDouble(&ok);
			if (ok && n != 0) {
				add(id, n);
				amount->clear();
			}
		};
		QObject::connect(add_b, &QPushButton::clicked, commit);
		QObject::connect(r.amount, &QLineEdit::returnPressed, commit);
		QWidget *owner = self;
		QObject::connect(more, &QToolButton::clicked, [id, more, owner] {
			QMenu m(more);
			m.addAction("Set to…", [id, owner] {
				auto g = goal(id);
				if (!g)
					return;
				bool ok = false;
				double now = view_of(*g, state(id)).total;
				double n = QInputDialog::getDouble(owner, "Set the goal", g->name + ": what it's at now", now, -1e12, 1e12, 2, &ok);
				if (ok)
					set_value(id, n);
			});
			m.addAction("Start over (back to 0)", [id, owner] {
				auto g = goal(id);
				if (g && QMessageBox::question(owner, "Start over", "Put " + g->name + " back to 0?") == QMessageBox::Yes)
					reset(id);
			});
			m.addSeparator();
			m.addAction("Test (shows a made-up one, not counted)", [id] { page_do(id.toStdString(), "test", 0); });
			m.addAction("Celebrate", [id] { page_do(id.toStdString(), "celebrate", 0); });
			if (auto g = goal(id); g && g->follow_total)
				m.addAction("Sync follower totals now", [] { sync_follows(); });
			m.addSeparator();
			m.addAction("Edit on the settings page…", [] { st::open_settings("goals"); });
			m.exec(more->mapToGlobal(QPoint(0, more->height())));
		});
		return r;
	}
};

Dock::Dock() : d(new Impl{this})
{
	d->build();
}

Dock::~Dock()
{
	delete d;
}

void Dock::shutdown()
{
	d->listener.reset();
	set_list_hook(nullptr);
}

} // namespace goals
