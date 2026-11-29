#include "app/TimelineWidget.h"

#include <QContextMenuEvent>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

#include <algorithm>

namespace hcad::app {

namespace {
constexpr int kCell = 30, kGap = 8, kMargin = 12, kTop = 7;
const QColor kAmber(255, 180, 60), kRed(230, 90, 80);
} // namespace

TimelineWidget::TimelineWidget(QWidget* parent) : QWidget(parent) {
  setMouseTracking(true);
  setObjectName("timeline");
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QSize TimelineWidget::sizeHint() const {
  return {kMargin * 2 + static_cast<int>(items_.size()) * (kCell + kGap) + 40, kCell + 2 * kTop + 4};
}
QSize TimelineWidget::minimumSizeHint() const { return {120, kCell + 2 * kTop + 4}; }

void TimelineWidget::setItems(std::vector<Item> items, int activeCount) {
  items_ = std::move(items);
  active_ = std::clamp(activeCount, items_.empty() ? 0 : 1, static_cast<int>(items_.size()));
  setMinimumWidth(sizeHint().width());
  updateGeometry();
  update();
}

void TimelineWidget::setCurrent(const QString& id) {
  current_ = id;
  update();
}

QRect TimelineWidget::cellRect(int i) const {
  // Gap before cell i is widened a little so the marker has room.
  return QRect(kMargin + i * (kCell + kGap), kTop, kCell, kCell);
}

int TimelineWidget::markerX(int activeCount) const {
  if (activeCount <= 0) return kMargin - kGap / 2;
  return cellRect(activeCount - 1).right() + 1 + kGap / 2;
}

int TimelineWidget::indexAt(const QPoint& p) const {
  for (int i = 0; i < static_cast<int>(items_.size()); ++i)
    if (cellRect(i).adjusted(-kGap / 2, -kTop, kGap / 2, kTop).contains(p)) return i;
  return -1;
}

int TimelineWidget::nearestGap(int x) const {
  int best = 1, bestD = 1 << 30;
  for (int n = 1; n <= static_cast<int>(items_.size()); ++n) {
    const int d = std::abs(markerX(n) - x);
    if (d < bestD) { bestD = d; best = n; }
  }
  return best;
}

QString TimelineWidget::toolTipFor(int i) const {
  if (i < 0 || i >= static_cast<int>(items_.size())) return {};
  const Item& it = items_[static_cast<size_t>(i)];
  QString s = QString("<b>%1</b> &nbsp;<span style='color:#9aa0a8'>%2</span><br>%3")
                .arg(it.id.toHtmlEscaped(), it.type.toHtmlEscaped(), it.summary.toHtmlEscaped());
  if (it.suppressed) s += "<br><i>Suppressed</i>";
  if (i >= active_) s += "<br><i>After the marker: not computed</i>";
  if (!it.error.isEmpty()) s += "<br><span style='color:#ff7a6a'>" + it.error.toHtmlEscaped() + "</span>";
  return s;
}

void TimelineWidget::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.fillRect(rect(), QColor(30, 32, 36));
  if (items_.empty()) {
    p.setPen(QColor(120, 124, 130));
    p.drawText(rect().adjusted(kMargin, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft,
               "Timeline: every modelling step appears here. Start with Create > New Sketch.");
    return;
  }
  const int shownActive = dragging_ ? dragActive_ : active_;
  for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
    const Item& it = items_[static_cast<size_t>(i)];
    const QRect r = cellRect(i);
    const bool after = i >= shownActive;
    const bool failed = it.status == doc::FeatureStatus::Error;
    p.setOpacity(after ? 0.35 : 1.0);
    QColor bg = failed ? QColor(120, 40, 36) : QColor(48, 51, 56);
    p.setPen(Qt::NoPen);
    p.setBrush(bg);
    p.drawRoundedRect(r, 5, 5);
    if (it.id == current_ || failed) {
      p.setPen(QPen(failed ? kRed : kAmber, 1.6));
      p.setBrush(Qt::NoBrush);
      p.drawRoundedRect(QRectF(r).adjusted(0.8, 0.8, -0.8, -0.8), 5, 5);
    }
    if (it.suppressed) p.setOpacity(after ? 0.2 : 0.45);
    it.icon.paint(&p, r.adjusted(3, 3, -3, -3), Qt::AlignCenter, QIcon::Normal, QIcon::Off);
    if (it.suppressed) {
      p.setOpacity(after ? 0.35 : 1.0);
      p.setPen(QPen(QColor(200, 203, 208), 1.6));
      p.drawLine(r.bottomLeft() + QPoint(5, -5), r.topRight() + QPoint(-5, 5));
    }
  }
  p.setOpacity(1.0);
  // Marker: amber bar with a grip on top.
  const int x = markerX(shownActive);
  p.setPen(QPen(kAmber, 3, Qt::SolidLine, Qt::RoundCap));
  p.drawLine(x, kTop - 3, x, kTop + kCell + 3);
  p.setPen(Qt::NoPen);
  p.setBrush(kAmber);
  p.drawPolygon(QPolygon{QPoint(x - 5, 1), QPoint(x + 5, 1), QPoint(x, 7)});
}

void TimelineWidget::mousePressEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton || items_.empty()) return;
  const int x = static_cast<int>(e->position().x());
  if (std::abs(x - markerX(active_)) <= 6) {
    dragging_ = true;
    dragActive_ = active_;
    setCursor(Qt::SizeHorCursor);
    return;
  }
  const int i = indexAt(e->position().toPoint());
  if (i >= 0) {
    current_ = items_[static_cast<size_t>(i)].id;
    update();
    emit stepClicked(current_);
  }
}

void TimelineWidget::mouseMoveEvent(QMouseEvent* e) {
  const int x = static_cast<int>(e->position().x());
  if (dragging_) {
    const int n = nearestGap(x);
    if (n != dragActive_) {
      dragActive_ = n;
      update();
    }
    return;
  }
  setCursor(!items_.empty() && std::abs(x - markerX(active_)) <= 6 ? Qt::SizeHorCursor : Qt::ArrowCursor);
}

void TimelineWidget::mouseReleaseEvent(QMouseEvent*) {
  if (!dragging_) return;
  dragging_ = false;
  unsetCursor();
  if (dragActive_ != active_) {
    active_ = dragActive_;
    update();
    emit markerMoved(active_);
  }
}

void TimelineWidget::mouseDoubleClickEvent(QMouseEvent* e) {
  const int i = indexAt(e->position().toPoint());
  if (i >= 0) emit stepDoubleClicked(items_[static_cast<size_t>(i)].id);
}

void TimelineWidget::contextMenuEvent(QContextMenuEvent* e) {
  const int i = indexAt(e->pos());
  if (i < 0) return;
  current_ = items_[static_cast<size_t>(i)].id;
  update();
  emit stepMenuRequested(current_, e->globalPos());
}

bool TimelineWidget::event(QEvent* e) {
  if (e->type() == QEvent::ToolTip) {
    auto* he = static_cast<QHelpEvent*>(e);
    const int i = indexAt(he->pos());
    if (i >= 0) QToolTip::showText(he->globalPos(), toolTipFor(i), this, cellRect(i));
    else QToolTip::hideText();
    return true;
  }
  return QWidget::event(e);
}

} // namespace hcad::app
