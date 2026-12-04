#pragma once

#include <QPainterPath>

QPainterPath parseSvgPath(QString data);
QPainterPath scrapeSvgPath(QString svg);	/// Scrapes an SVG and reads parses the first d=""

