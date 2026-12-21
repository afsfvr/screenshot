#ifndef LONGWIDGET_H
#define LONGWIDGET_H

#include <QWidget>
#include <QPushButton>
#include <QImage>
#include <QMenu>
#include <QLabel>
#include <QTimer>
#include <QReadWriteLock>
#include <atomic>
#include <thread>

#include "BlockQueue.h"

class LongWidget : public QWidget {
    Q_OBJECT
public:
    struct Data {
        QImage image;
        bool down;
    };
    explicit LongWidget(const QImage &image, const QRect &rect, const QSize &size, QMenu *menu, qreal ratio);
    ~LongWidget() override;

public slots:
    void mouseWheel(bool down);

protected:
    void paintEvent(QPaintEvent *event) override;

private slots:
    void edit();
    void save();
    void updateLabel();
    void captureFrame();
    void settleScroll();
    void showStatus(const QString &text);

private:
    void init();
    void stop();
    QImage screenshot();
    void hideCaptureOverlays();
    void restoreCaptureOverlays();
    void finalizeCapture();
    void waitForWorker();

    QImage m_image;
    QImage m_preview;
    QWidget *m_widget = nullptr;
    QLabel *m_label = nullptr;
    QRect m_screen;
    QSize m_size;
    QMenu *m_tray_menu = nullptr;
    QAction *m_action = nullptr;

    QReadWriteLock m_lock;
    BlockQueue<Data> m_queue;
    std::thread *m_thread = nullptr;
    std::atomic<bool> m_workerDone{false};
    qreal m_ratio = 1.0;

    QTimer *m_captureTimer = nullptr;
    QTimer *m_settleTimer = nullptr;
    QTimer *m_statusTimer = nullptr;
    QString m_status;
    QImage m_lastThumb;
    bool m_pendingWheel = false;
    bool m_settlePending = false;
    bool m_preferDown = true;
    bool m_overlaysHidden = false;
    bool m_widgetWasVisible = false;
    bool m_labelWasVisible = false;
    bool m_finishing = false;
    bool m_stopped = false;
    qint64 m_lastStatus = 0;
};

#endif // LONGWIDGET_H
