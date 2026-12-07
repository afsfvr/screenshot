#ifndef TOOL_H
#define TOOL_H

#include <QWidget>
#include <QPen>
#include <QFileDialog>
#include <QColorDialog>

#include "Shape.h"
#include "MySliderStyle.h"
namespace Ui {
class Tool;
}

class Tool : public QWidget
{
    Q_OBJECT

    enum class ShapeEnum {
        Null,
        Rectangle,
        Ellipse,
        StraightLine,
        Line,
        Arrow,
        Text,
    };

public:
    static QString savePath;
    explicit Tool(QWidget *parent);
    ~Tool();
    bool isDraw();
    Shape *getShape(const QPoint &point);
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void setEditShow(bool show);
    void setInMainWindow(bool show);

public slots:
    void choosePath();
    void penChange(int value = -1);
    void setDraw(ShapeEnum shape);
    void topChange();
    void clickTransparency();
    void setUndoAvailable(bool available);
    void setRedoAvailable(bool available);

signals:
    void undo();
    void redo();
    void save(const QString &path = "");
    void cancel();
    void penChanged(const QPen &pen, bool draw);
    void clickTop();
    void topChanged(bool top);
    void opacityChanged(int value);
#ifdef LONG_SCREENSHOT
    void longScreenshot();
#endif // LONG_SCREENSHOT
#ifdef OCR
    void ocr();
#endif // OCR
#ifdef QRCODE
    void qrCode();
#endif // QRCODE

private:
    void lostFocus();
    int getMaxWidth();

    Ui::Tool *ui;
    QPen m_pen;
    Shape *m_shape;
    bool m_ignore;
    QFont m_font;
    bool m_is_main;
    MySliderStyle *m_style;
#ifdef OCR
    QPushButton *m_ocr = nullptr;
#endif // OCR
#ifdef QRCODE
    QPushButton *m_qrcode = nullptr;
#endif // QRCODE
};

#endif // TOOL_H
