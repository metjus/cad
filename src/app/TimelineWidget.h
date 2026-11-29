#pragma once
#include "document/Feature.h"

#include <QIcon>
#include <QString>
#include <QWidget>
#include <vector>

namespace hcad::app {

// Horizontal design history: one icon per feature, in order. The amber
// marker sits after the last computed feature; drag it to roll the model
// back to an earlier step. Steps after the marker are dimmed, failed steps
// are red, suppressed steps are struck through. Hovering a step shows what
// it is. Undo/redo never appear here: they are not modelling steps.
class TimelineWidget : public QWidget {
  Q_OBJECT
public:
  struct Item {
    QString id;
    QString type;
    QString summary;
    QString error;
    QIcon icon;
    doc::FeatureStatus status = doc::FeatureStatus::NotComputed;
    bool suppressed = false;
  };

  explicit TimelineWidget(QWidget* parent = nullptr);

  // activeCount = number of steps before the marker (1..items.size()).
  void setItems(std::vector<Item> items, int activeCount);
  void setCurrent(const QString& id);
  const std::vector<Item>& items() const { return items_; }
  int activeCount() const { return active_; }

  // Geometry helpers (logical pixels), public for tests.
  QRect cellRect(int index) const;
  int markerX(int activeCount) const;
  int indexAt(const QPoint& p) const;
  QString toolTipFor(int index) const;

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

signals:
  void stepClicked(const QString& id);
  void stepDoubleClicked(const QString& id);
  void stepMenuRequested(const QString& id, const QPoint& globalPos);
  void markerMoved(int activeCount);

protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void contextMenuEvent(QContextMenuEvent*) override;
  bool event(QEvent*) override;

private:
  int nearestGap(int x) const;

  std::vector<Item> items_;
  int active_ = 0;
  QString current_;
  bool dragging_ = false;
  int dragActive_ = 0;
};

} // namespace hcad::app
