#include "navbuttons.h"

#include <QtWidgets>

#include "util/objecteventlistener.h"
#include "util/scopefn.h"
#include "private/aerothemesettings.h"

using namespace Aero;
using namespace Aero::Private;

NavButtons::NavButtons(QWidget *parent) :
	m_background(":/AeroQt/navButtons/background.png"),
	m_menu(nullptr)
{
	m_back	= makeBack(this);
	m_forward	= makeForward(this);
	m_menuButton = new ImageButton(
		":/AeroQt/navButtons/normal.png",
		":/AeroQt/navButtons/hover.png",
		":/AeroQt/navButtons/pressed.png",
		":/AeroQt/navButtons/disabled.png",
		0,
		this
	);
	m_menuButton->setVisible(false);

	setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	setFixedSize(minimumSizeHint());

	m_back->move(-1, 1);
	m_forward->move(28, 1);
	m_menuButton->move(51, 3);

	//

	connect(this, &NavButtons::menuChanged, [=](QMenu *menu){
		m_menuButton->setMenu(m_menu);
		m_menuButton->setVisible(m_menu != nullptr);
		setFixedSize(minimumSizeHint());   // Refresh size. NavButtons doesn't request area for the hidden menu button

		if (m_menu) {
			onEvent(m_menu, QEvent::EnabledChange, [&](QEvent *) {
				m_menuButton->setEnabled(m_menu->isEnabled());
			});		// ObjectEventListener deregisters this listener automatically when the object gets deleted
		}
	});
}

QPushButton *NavButtons::makeForward(QWidget *parent)
{
	return new ImageButton(
		":/AeroQt/navButtons/forward/normal.png",
		":/AeroQt/navButtons/forward/hover.png",
		":/AeroQt/navButtons/forward/pressed.png",
		":/AeroQt/navButtons/forward/disabled.png",
		AeroThemeSettings::self()->noFadeNavButtons() ? 0 : 200,
		parent
	);
}

QPushButton *NavButtons::makeBack(QWidget *parent)
{
	return new ImageButton(
		":/AeroQt/navButtons/back/normal.png",
		":/AeroQt/navButtons/back/hover.png",
		":/AeroQt/navButtons/back/pressed.png",
		":/AeroQt/navButtons/back/disabled.png",
		AeroThemeSettings::self()->noFadeNavButtons() ? 0 : 200,
		parent
	);
}

QPushButton *NavButtons::makeOrb(QPainterPath glyph, QWidget *parent)
{
	QPixmap normal(":/AeroQt/navButtons/blank/normal.png");
	QPixmap hover(":/AeroQt/navButtons/blank/hover.png");
	QPixmap pressed(":/AeroQt/navButtons/blank/pressed.png");
	QPixmap disabled(":/AeroQt/navButtons/blank/disabled.png");

	// Normalize path

	auto targetRect = normal.rect() + also {
		it.setSize(it.size() * 0.45);
		it.moveCenter(normal.rect().center());
	};

	QRectF bounds = glyph.boundingRect();
	qreal scale = targetRect.height() / bounds.height();

	glyph = QTransform() + let {
		it.translate(targetRect.left(), targetRect.top());
		it.scale(scale, scale);
		it.translate(-bounds.left(), -bounds.top());
		return it.map(glyph);
	};

	//

	auto drawGlyphNormal = [&](QPixmap *pixmap) {
		QPainter p(pixmap);
		p.setRenderHint(QPainter::Antialiasing, true);

		auto gradient = QLinearGradient(glyph.boundingRect().topLeft(), glyph.boundingRect().bottomLeft()) + also {
			it.setColorAt(0.44, Qt::white);
			it.setColorAt(0.93, QColor("#bababa"));
		};

		p.fillPath(glyph, gradient);
		p.strokePath(glyph, QPen(QColor(0,0,0,128), 1));
	};

	drawGlyphNormal(&normal);
	drawGlyphNormal(&hover);
	drawGlyphNormal(&pressed);

	{
		QPainter p(&disabled);
		p.setRenderHint(QPainter::Antialiasing, true);

		p.fillPath(glyph, QColor(255, 255, 255, 64));
		p.strokePath(glyph, QPen(QColor(0,0,0,64), 1));
	}

	return new ImageButton(
		normal,
		hover,
		pressed,
		disabled,
		AeroThemeSettings::self()->noFadeNavButtons() ? 0 : 200,
		parent
	);
}

QSize NavButtons::minimumSizeHint() const
{
	return m_background.size() + (m_menu ? QSize() : QSize(-13, 0));
}

void NavButtons::paintEvent(QPaintEvent *)
{
	QPainter p(this);

	p.drawPixmap(0, 0, m_background);
}

// This is to fix sth on atmk's system, it will disappear eventually, please ignore
extern "C" {
	void _ZN4Aero10NavButtons11menuChangedERP5QMenu(NavButtons *that, QMenu **men) {
		that->menuChanged(*men);
	}
}
