#include "path.h"

#include <QDebug>
#include <QRegularExpression>

#include <functional>

QPainterPath parseSvgPath(QString data)
{
	// https://developer.mozilla.org/en-US/docs/Web/SVG/Tutorials/SVG_from_scratch/Paths
	// https://doc.qt.io/qt-6/qpainterpath.html
	// https://doc.qt.io/qt-6/qregularexpression.html

	QPainterPath path;

	struct {
		const char *pattern;
		std::function<void(QList<float>&)> run;
	} cmds[] = {
		// Lines

		{ R"(M\s*(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?))",	[&](auto params) { path.moveTo(params[0], params[1]); } },
		{ R"(L\s*(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?))",	[&](auto params) { path.lineTo(params[0], params[1]); } },
		{ R"(H\s*(-?\d+(?:\.\d+)?))",	[&](auto params) { path.lineTo(params[0], path.currentPosition().y()); } },
		{ R"(V\s*(-?\d+(?:\.\d+)?))",	[&](auto params) { path.lineTo(path.currentPosition().x(), params[0]); } },

		// Curves

		{
			R"(C\s*(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?)\s*,?\s*(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?)\s*,?\s*(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?))",
			[&](auto p) { path.cubicTo(p[0], p[1], p[2], p[3], p[4], p[5]); }
		},
		{ R"(S\s*(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?)\s*,?\s*(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?))",	[&](auto p) { qCritical("Not implemented yet"); } },
		{ R"(Q\s*(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?)\s*,?\s*(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?))",	[&](auto p) { qCritical("Not implemented yet"); } },
		{ R"(T\s*(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?))",	[&](auto p) { qCritical("Not implemented yet"); } },

		// Arcs

		{
			R"(A\s*(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?)\s+(-?\d+(?:\.\d+)?))",
			[&](auto p) { qCritical("Not implemented yet"); }
		},

		//

		{ R"(Z)",	[&](auto params) { path.closeSubpath(); } },
	};

	while (data.length() > 0) {
		data = data.trimmed();

		bool didMatch = false;
		for (auto cmd: cmds) {
			if (auto match = QRegularExpression(QString("^") + cmd.pattern, QRegularExpression::CaseInsensitiveOption).match(data); match.hasMatch()) {
				didMatch = true;

				bool relativeCoords = match.captured()[0].isLower();

				QList<float> params;
				for (QString param : match.capturedTexts().mid(1)) { // Ignore the global capture
					float val = param.toFloat();

					if (relativeCoords) {
						if (match.captured()[0] == "a") { // Arcs have the relative coords at the 6th and 7th positions
							if (params.length() == 5)
								val += path.currentPosition().x();
							if (params.length() == 6)
								val += path.currentPosition().y();
						}
						else {
							if (params.length() % 2 == 0 && match.captured()[0] != "v")
								val += path.currentPosition().x();
							else
								val += path.currentPosition().y();
						}
					}

					params.append(val);
				}

				// qDebug() << match.captured()[0] << params;

				cmd.run(params);

				data = data.mid(match.captured().length());
			}
		}

		if (!didMatch) {
			qDebug() << "Error parsing SVG path, unknown command" << data[0];

			break;
		}
	}

	return path;
}

QPainterPath scrapeSvgPath(QString svg)
{
	QRegularExpression scraper("d=\"(.*?)\"");

	QString data;
	if (auto match = scraper.match(svg); match.hasMatch())
		data = match.captured(1);

	return parseSvgPath(data);
}
