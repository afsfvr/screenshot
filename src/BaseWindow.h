#ifndef BASEWINDOW_H
#define BASEWINDOW_H

#include <QWidget>
#include <QApplication>
#include <QScreen>
#include <QPainter>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QDebug>
#include <QVector>
#include <QClipboard>
#include <QPainterPath>
#include <QLineEdit>
#include <QDateTime>
#include <QUndoStack>

#include "Shape.h"
#include "Tool.h"

struct Snapshot {
    QVector<Shape*> shapes;
    QRect rect;
    QPainterPath path;

    Snapshot() = default;
    Snapshot(const Snapshot &other);
    Snapshot(Snapshot &&other) noexcept;
    Snapshot &operator=(const Snapshot &other);
    Snapshot &operator=(Snapshot &&other) noexcept;
    ~Snapshot();
};

class BaseWindow : public QWidget
{
    Q_OBJECT
public:
    explicit BaseWindow(QWidget *parent = nullptr);
    virtual ~BaseWindow();

    void restoreSnapshot(const Snapshot &snapshot);

protected:
    virtual void keyPressEvent(QKeyEvent *event) override;
    virtual void mouseDoubleClickEvent(QMouseEvent *event) override;
    virtual bool eventFilter(QObject *watched, QEvent *event) override;
    virtual void timerEvent(QTimerEvent *event) override;

    QRect getRect(const QPoint &p1, const QPoint &p2);
    void setShape(const QPoint &point);
    void cancelTextEdit();
    virtual bool isValid() const = 0;
    virtual QRect getGeometry() const = 0;
    QPoint getScreenPoint(const QPoint &point);
    QRect getScreenRect(const QRect &rect);

    Snapshot takeSnapshot() const;

signals:
    void choosePath();

protected slots:
    virtual void undo();
    virtual void redo();
    virtual void save(const QString &path="") = 0;
    virtual void end() = 0;
    virtual void saveColor();
    virtual int addTip(const QString &text, int duration = 3000);
    virtual bool removeTip(int id);
    virtual bool removeTip(const QString &text);
    void clearDraw();
    void clearStack();
    void drawTips(QPainter &painter);
    void setCursorShape(Qt::CursorShape cursor=Qt::ArrowCursor);
    void beginOperation();
    void commitOperation(const QString &text = QString());
    void cancelOperation();

protected:
    QImage m_image;
    QVector<Shape*> m_vector;
    QPainterPath m_path;
    bool m_press;
    QPoint m_point;
    QRect m_rect;
    Shape *m_shape;
    Shape *m_move_shape = nullptr;
    Tool *m_tool;
    QLineEdit *m_edit;
    Text *m_edit_text = nullptr;
    bool m_ignore;
    Qt::CursorShape m_cursor;
    qreal m_ratio;
    QPoint m_mouse_pos;

    QUndoStack *m_undoStack = nullptr;
    Snapshot m_pending;
    bool m_hasPending = false;
    bool m_operationDirty = false;

    struct TipStruct {
        int id;
        QString text;
        qint64 time;
        int duration=2000;
    };
    QVector<TipStruct> m_tips;
};

template<typename T>
void safeDelete(T *&ptr) {
    if (ptr != nullptr) {
        delete ptr;
        ptr = nullptr;
    }
}

#endif // BASEWINDOW_H
