#ifndef TOPWIDGET_H
#define TOPWIDGET_H

#include <QWidget>
#include <QMenu>
#include <QTextEdit>
#include <QLabel>

#include "BaseWindow.h"
#ifdef OCR
#include "Ocr.h"
#endif // OCR
#ifdef QRCODE
#include "ZXingQt.h"
struct QrCodeResult {
    QPainterPath path;
    QString text;
};

#endif // QRCODE

class TopWidget : public BaseWindow {
    Q_OBJECT
public:
    explicit TopWidget(QImage &image, const QRect &rect, QMenu *menu, qreal ratio);
    explicit TopWidget(QImage &&image, QVector<Shape*> &vector, const QRect &rect, QMenu *menu, qreal ratio);
    explicit TopWidget(QImage &image, QPainterPath &&path, QVector<Shape*> &vector, const QRect &rect, QMenu *menu, qreal ratio);
    virtual ~TopWidget();
    void showTool();

public slots:
    void scaleKeyChanged(bool value);
#ifdef OCR
    void ocrStart();
    void ocrEnd(const QVector<Ocr::OcrResult> &result);
#endif // OCR
#ifdef QRCODE
    void onQrCode();
    void onGenerateQRCode();
#endif // QRCODE
#ifdef Q_OS_LINUX
    void mouseRelease(QSharedPointer<QMouseEvent> event);
#endif // Q_OS_LINUX

protected:
#if defined (OCR) || defined (QRCODE)
    bool eventFilter(QObject *watched, QEvent *event) override;
#endif 
    void timerEvent(QTimerEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void moveEvent(QMoveEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    inline void mouseDoubleClickEvent(QMouseEvent *event) override { QWidget::mouseDoubleClickEvent(event); }
    void focusOutEvent(QFocusEvent *event) override;
    inline bool isValid() const override { return true; }
    QRect getGeometry() const override;

private slots:
    void save(const QString &path="") override;
    void end() override;
    void topChange(bool top);
    void moveTop();
    void updateOpacity(int value);
    void copyImage();
    void copyWidget();
#if defined (OCR) || defined (QRCODE)
    void copyText();
    void editText();
#endif // defined (OCR) || defined (QRCODE)
#ifdef OCR
    void copyAllText();
#endif // OCR

private:
    void init();
    bool contains(const QPoint &point);
    bool ensureScaledImage();
    void scaleWidget(int delta);
    void scaleWidget(float ratio);
    void scrollWidget(int delta);
#if defined (OCR) || defined (QRCODE)
    void hideWidget();
#endif // defined (OCR) || defined (QRCODE)

private:
    QMenu *tray_menu;
    QMenu *m_menu;
    QSize m_screen_size;

#ifdef OCR
    int m_ocr_timer = -1;
    QPoint m_center;
    int m_radius, m_radius1, m_angle;
    QVector<Ocr::OcrResult> m_ocr;
    QLabel *m_score_label = nullptr;
    QPushButton *m_copy_all_button = nullptr;
#endif // OCR

#ifdef QRCODE
    QVector<QrCodeResult> m_qrcodes;
#endif // QRCODE

#if defined (OCR) || defined (QRCODE)
    QWidget *m_widget = nullptr;
    QTextEdit *m_text = nullptr;
    QPushButton *m_edit_button = nullptr;
    quintptr m_current_ptr = 0;
#endif // defined (OCR) || defined (QRCODE)

#ifdef Q_OS_LINUX
    bool m_move = false;
#endif // Q_OS_LINUX

    int m_offsetY = 0;
    const int m_max_offset = 0;
    int m_scroll_timer = -1;
    int m_ratio_timer = -1;
    const QSize m_origin;
    bool m_scale_ctrl = true;
    float m_scale_ratio = 1;
    QImage m_scaled_image;
    qreal m_scaled_scale = 0;

    QMenu *m_right_menu = nullptr;
    QAction *m_disable_edit = nullptr;
    QAction *m_disable_tool = nullptr;
    QAction *m_lock_pos = nullptr;
    QAction *m_lock_scale = nullptr;
};

#endif // TOPWIDGET_H
