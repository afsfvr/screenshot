#include "LongWidget.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDebug>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QPainter>
#include <QScreen>
#include <QTextOption>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <exception>
#include <string>

#include "LongStitcher.h"
#include "TopWidget.h"
#include "mainwindow.h"

namespace {

constexpr int kCaptureIntervalMs = 90;
constexpr int kCaptureAfterHideMs = 110;
constexpr int kSettleDelayMs = 280;
constexpr int kPreviewIntervalMs = 200;

QImage makeThumb(const QImage &image)
{
    if (image.isNull())
        return {};
    return image.scaled(64, 64, Qt::IgnoreAspectRatio, Qt::FastTransformation)
        .convertToFormat(QImage::Format_RGB32);
}

QImage makePreview(const QImage &image)
{
    if (image.isNull())
        return {};
    const QSize maxSize{1280, 2048};
    if (image.width() <= maxSize.width() && image.height() <= maxSize.height())
        return image;
    return image.scaled(maxSize, Qt::KeepAspectRatio, Qt::FastTransformation);
}

QImage matToImage(const cv::Mat &mat)
{
    if (mat.empty() || mat.type() != CV_8UC3)
        return {};
    return QImage(mat.data, mat.cols, mat.rows, int(mat.step), QImage::Format_BGR888).copy();
}

QString failureText(LongStitcher::Reason reason, const std::string &detail)
{
    switch (reason) {
    case LongStitcher::Reason::TooLarge:
        return QStringLiteral("已到达长截图长度上限，请先保存");
    case LongStitcher::Reason::NoOverlap:
        return QStringLiteral("滚动过快，未能找到重叠区域，请放慢滚动");
    case LongStitcher::Reason::Ambiguous:
        return QStringLiteral("页面存在重复内容，无法唯一定位，请调整选区后重试");
    case LongStitcher::Reason::LowConfidence:
        return QStringLiteral("重叠区域变化过大，本帧已跳过");
    case LongStitcher::Reason::InvalidFrame:
        return QStringLiteral("采集帧异常，本帧已跳过");
    default:
        return detail.empty() ? QStringLiteral("长截图拼接失败") : QString::fromStdString(detail);
    }
}

void mergePicture(LongWidget *widget, const QImage &initial, QImage *bigImage, QImage *previewImage,
                  QReadWriteLock *lock, BlockQueue<LongWidget::Data> *queue, std::atomic<bool> *done)
{
    try {
        cv::Mat initialMat;
        if (!initial.isNull()) {
            initialMat = cv::Mat(initial.height(), initial.width(), CV_8UC3,
                                 const_cast<uchar *>(initial.constBits()), initial.bytesPerLine())
                             .clone();
        }

        LongStitcher stitcher(initialMat);
        bool dirty = false;
        QElapsedTimer sincePublish;
        sincePublish.start();

        auto publish = [&]() {
            if (!dirty)
                return;
            QImage image = matToImage(stitcher.image());
            if (!image.isNull()) {
                QImage preview = makePreview(image);
                lock->lockForWrite();
                bigImage->swap(image);
                previewImage->swap(preview);
                lock->unlock();
                QMetaObject::invokeMethod(widget, "updateLabel", Qt::QueuedConnection);
            }
            dirty = false;
            sincePublish.restart();
        };

        LongWidget::Data data;
        while (queue->dequeue(&data)) {
            if (data.image.isNull() || data.image.width() < 16 || data.image.height() < 16)
                continue;

            try {
                cv::Mat frame(data.image.height(), data.image.width(), CV_8UC3,
                              const_cast<uchar *>(data.image.constBits()), data.image.bytesPerLine());
                const LongStitcher::Result result = stitcher.addFrame(frame, data.down);
                if (result.status == LongStitcher::ResultStatus::Merged) {
                    dirty = true;
                    if (sincePublish.elapsed() >= kPreviewIntervalMs)
                        publish();
                } else if (result.status == LongStitcher::ResultStatus::Failed) {
                    const QString text = failureText(result.reason, result.detail);
                    QMetaObject::invokeMethod(widget, "showStatus", Qt::QueuedConnection,
                                              Q_ARG(QString, text));
                }
            } catch (const std::exception &e) {
                QMetaObject::invokeMethod(
                    widget, "showStatus", Qt::QueuedConnection,
                    Q_ARG(QString,
                          QStringLiteral("长截图处理异常：%1").arg(QString::fromLocal8Bit(e.what()))));
            }
        }
        publish();
    } catch (const std::exception &e) {
        qWarning() << "长截图线程异常:" << e.what();
    } catch (...) {
        qWarning() << "长截图线程异常: 未知错误";
    }

    done->store(true, std::memory_order_release);
}

} // namespace

LongWidget::LongWidget(const QImage &image, const QRect &rect, const QSize &size, QMenu *menu,
                       qreal ratio)
    : m_widget(nullptr), m_label(nullptr), m_size(size), m_tray_menu(menu), m_ratio(ratio)
{
    m_image = image.convertToFormat(QImage::Format_BGR888);

    m_screen = rect;
    const QRect border = rect.adjusted(-2, -2, 2, 2);
    setFixedSize(border.size());
    setGeometry(border);

    if (m_tray_menu) {
        m_action = m_tray_menu->addAction(
            QString("long(%1,%2 %3x%4)")
                .arg(m_screen.x())
                .arg(m_screen.y())
                .arg(m_screen.width() * m_ratio)
                .arg(m_screen.height() * m_ratio),
            this, &LongWidget::edit);
    }

    m_captureTimer = new QTimer{this};
    m_captureTimer->setSingleShot(true);
    connect(m_captureTimer, &QTimer::timeout, this, &LongWidget::captureFrame);

    m_settleTimer = new QTimer{this};
    m_settleTimer->setSingleShot(true);
    connect(m_settleTimer, &QTimer::timeout, this, &LongWidget::settleScroll);

    m_statusTimer = new QTimer{this};
    m_statusTimer->setSingleShot(true);
    connect(m_statusTimer, &QTimer::timeout, this, [this]() {
        m_status.clear();
        updateLabel();
    });

    m_lastThumb = makeThumb(m_image);
    m_preview = makePreview(m_image);

    const QImage initial = m_image;
    m_thread = new std::thread{[this, initial]() {
        mergePicture(this, initial, &m_image, &m_preview, &m_lock, &m_queue, &m_workerDone);
    }};

    init();
    show();
}

LongWidget::~LongWidget()
{
    stop();
}

void LongWidget::mouseWheel(bool down)
{
    if (m_finishing || m_stopped || m_captureTimer == nullptr)
        return;

    m_preferDown = down;
    m_pendingWheel = true;
    m_settlePending = false;
    m_settleTimer->start(kSettleDelayMs);

    hideCaptureOverlays();
    if (!m_captureTimer->isActive())
        m_captureTimer->start(m_overlaysHidden ? kCaptureAfterHideMs : kCaptureIntervalMs);
}

void LongWidget::captureFrame()
{
    if (m_finishing || m_stopped)
        return;

    const bool requested = m_pendingWheel || m_settlePending;
    m_pendingWheel = false;
    if (!requested)
        return;

    const QImage image = screenshot();
    if (!image.isNull()) {
        const QImage thumb = makeThumb(image);
        if (!(thumb == m_lastThumb)) {
            m_lastThumb = thumb;
            m_queue.enqueue({image, m_preferDown});
        }
    }

    if (m_settlePending && !m_pendingWheel) {
        m_settlePending = false;
        restoreCaptureOverlays();
    } else if (m_pendingWheel) {
        m_captureTimer->start(kCaptureIntervalMs);
    }
}

void LongWidget::settleScroll()
{
    if (m_finishing || m_stopped)
        return;

    m_settlePending = true;
    hideCaptureOverlays();
    if (!m_captureTimer->isActive())
        m_captureTimer->start(kCaptureIntervalMs);
}

void LongWidget::showStatus(const QString &text)
{
    if (text.isEmpty())
        return;

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastStatus < 2000)
        return;
    m_lastStatus = now;

    m_status = text;
    m_statusTimer->start(3000);
    updateLabel();
}

void LongWidget::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    QPainter painter{this};
    QPen pen{Qt::red};
    pen.setWidth(1);
    painter.setPen(pen);
    painter.drawRect(0, 0, width() - 1, height() - 1);
}

void LongWidget::edit()
{
    if (m_finishing)
        return;

    finalizeCapture();
    waitForWorker();
    stop();

    QImage image;
    m_lock.lockForRead();
    image = m_image;
    m_lock.unlock();

    if (MainWindow::instance()) {
        auto *top = new TopWidget(image, m_screen.adjusted(-1, -1, 1, 1), m_tray_menu, m_ratio);
        MainWindow::instance()->connectTopWidget(top);
    }
    close();
}

void LongWidget::save()
{
    if (m_finishing)
        return;

    finalizeCapture();
    waitForWorker();
    stop();

    QImage image;
    m_lock.lockForRead();
    image = m_image;
    m_lock.unlock();

    if (QClipboard *clipboard = QApplication::clipboard())
        clipboard->setImage(image);

    close();
}

void LongWidget::updateLabel()
{
    if (m_label == nullptr)
        return;

    QList<QScreen *> screens = QApplication::screens();
    QSize desktop;
    for (QScreen *screen : screens) {
        const QRect rect = screen->geometry();
        desktop.setWidth(qMax(rect.right() + 1, desktop.width()));
        desktop.setHeight(qMax(rect.bottom() + 1, desktop.height()));
    }

    const QRect geo = geometry();
    const int width = geo.width();
    const int right = desktop.width() - geo.right();
    QSize target(width, geo.bottom() - 10);

    bool showRight = true;
    if (right > width + 10) {
        showRight = true;
    } else if (geo.left() > width + 10) {
        showRight = false;
    } else if (geo.left() > right) {
        showRight = false;
        target.setWidth(geo.left() - 10);
    } else {
        showRight = true;
        target.setWidth(right - 10);
    }

    if (target.width() < 16 || target.height() < 16)
        return;

    QImage image;
    m_lock.lockForRead();
    image = m_preview;
    m_lock.unlock();

    if (image.isNull())
        return;
    image = image.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (image.isNull())
        return;

    if (!m_status.isEmpty()) {
        image = image.convertToFormat(QImage::Format_RGB32);
        QPainter painter{&image};
        QFont font = painter.font();
        font.setPixelSize(14);
        painter.setFont(font);

        const int margin = 4;
        const int padding = 4;
        const QFontMetrics fm{font};
        const int maxTextWidth = qMax(16, image.width() - margin * 2 - padding * 2);
        const QRect textRect =
            fm.boundingRect(QRect(0, 0, maxTextWidth, image.height()), Qt::TextWordWrap, m_status);
        const int barWidth = qMin(textRect.width() + padding * 2, image.width() - margin * 2);
        const int barHeight = qMin(textRect.height() + padding * 2, image.height() - margin * 2);
        const QRect barRect(margin, qMax(margin, image.height() - margin - barHeight), barWidth,
                            barHeight);
        painter.fillRect(barRect, QColor(0, 0, 0, 150));
        painter.setPen(Qt::white);
        QTextOption option;
        option.setAlignment(Qt::AlignLeft | Qt::AlignTop);
        option.setWrapMode(QTextOption::WordWrap);
        painter.drawText(barRect.adjusted(padding, padding, -padding, -padding), m_status, option);
    }

    QPoint point;
    point.setX(showRight ? geo.right() + 10 : geo.left() - image.width() - 10);
    point.setY(target.height() - image.height() + 11);
    m_label->setFixedSize(image.size());
    m_label->setPixmap(QPixmap::fromImage(image));
    m_label->move(point);
}

void LongWidget::init()
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_DeleteOnClose);

    setVisible(true);
    activateWindow();
    update();

    m_widget = new QWidget{this};
    m_widget->setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    m_widget->setAttribute(Qt::WA_DeleteOnClose);
    connect(m_widget, &QWidget::destroyed, this, [this]() {
        this->m_widget = nullptr;
        if (!this->m_stopped)
            this->close();
    });

    QHBoxLayout *layout = new QHBoxLayout{m_widget};
    layout->setSpacing(2);
    layout->setContentsMargins(0, 0, 0, 0);

    QPushButton *edit = new QPushButton{m_widget};
    edit->setToolTip("编辑");
    edit->setFixedSize(24, 24);
    edit->setIcon(QIcon(":/images/pencil.png"));
    connect(edit, &QPushButton::clicked, this, &LongWidget::edit);
    layout->addWidget(edit);

    QPushButton *cancel = new QPushButton{m_widget};
    cancel->setToolTip("取消");
    cancel->setFixedSize(24, 24);
    cancel->setIcon(QIcon(":/images/cancel.png"));
    connect(cancel, &QPushButton::clicked, this, &LongWidget::close);
    layout->addWidget(cancel);

    QPushButton *ok = new QPushButton{m_widget};
    ok->setToolTip("保存到剪贴板");
    ok->setFixedSize(24, 24);
    ok->setIcon(QIcon(":/images/ok.png"));
    connect(ok, &QPushButton::clicked, this, &LongWidget::save);
    layout->addWidget(ok);

    m_widget->setFixedSize(76, 24);
    QPoint point{0, 0};
    const QRect rect = geometry();
    if (rect.bottom() + 24 <= m_size.height()) {
        point.setY(rect.bottom());
    } else if (rect.top() >= 24) {
        point.setY(rect.top() - 24);
    } else {
        point.setY(rect.top());
    }
    if (rect.left() + 50 <= m_size.width()) {
        point.setX(rect.left());
    } else if (rect.left() >= 50) {
        point.setX(rect.left() - 50);
    }
    m_widget->move(point);
    m_widget->show();
    m_widget->activateWindow();

    m_label = new QLabel{this};
    m_label->setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    m_label->setAttribute(Qt::WA_DeleteOnClose);
    m_label->setStyleSheet("border: 1px solid red;");
    connect(m_label, &QWidget::destroyed, this, [this]() {
        this->m_label = nullptr;
        if (!this->m_stopped)
            this->close();
    });
    m_label->show();
    updateLabel();
}

void LongWidget::stop()
{
    if (m_stopped)
        return;
    m_stopped = true;
    m_finishing = true;

    if (m_captureTimer)
        m_captureTimer->stop();
    if (m_settleTimer)
        m_settleTimer->stop();
    if (m_statusTimer)
        m_statusTimer->stop();

    hide();
    m_queue.clear();
    m_queue.close();

    if (m_widget) {
        m_widget->close();
        m_widget->deleteLater();
        m_widget = nullptr;
    }
    if (m_label) {
        m_label->close();
        m_label->deleteLater();
        m_label = nullptr;
    }
    if (m_thread) {
        m_thread->join();
        delete m_thread;
        m_thread = nullptr;
    }
    if (m_action) {
        m_action->deleteLater();
        m_action = nullptr;
    }
}

QImage LongWidget::screenshot()
{
    QScreen *screen = QGuiApplication::screenAt(m_screen.center());
    if (screen == nullptr)
        screen = QApplication::primaryScreen();
    if (screen == nullptr)
        return {};

    const QRect screenGeometry = screen->geometry();
    const QRect logical = m_screen.intersected(screenGeometry);
    if (logical.isEmpty())
        return {};

    const qreal ratio = screen->devicePixelRatio();
    const int x = int((logical.left() - screenGeometry.left()) * ratio);
    const int y = int((logical.top() - screenGeometry.top()) * ratio);
    const int w = int(logical.width() * ratio);
    const int h = int(logical.height() * ratio);
    if (w <= 0 || h <= 0)
        return {};

    const QPixmap pixmap = screen->grabWindow(0);
    if (pixmap.isNull())
        return {};

    return pixmap.copy(x, y, w, h).toImage().convertToFormat(QImage::Format_BGR888);
}

void LongWidget::hideCaptureOverlays()
{
    if (m_overlaysHidden)
        return;

    bool hid = false;
    if (m_widget && m_widget->isVisible() && m_widget->geometry().intersects(m_screen)) {
        m_widgetWasVisible = true;
        m_widget->hide();
        hid = true;
    }
    if (m_label && m_label->isVisible() && m_label->geometry().intersects(m_screen)) {
        m_labelWasVisible = true;
        m_label->hide();
        hid = true;
    }
    m_overlaysHidden = hid;
}

void LongWidget::restoreCaptureOverlays()
{
    if (!m_overlaysHidden)
        return;

    m_overlaysHidden = false;
    if (m_widget && m_widgetWasVisible) {
        m_widget->show();
        m_widget->raise();
    }
    if (m_label && m_labelWasVisible) {
        m_label->show();
        m_label->raise();
    }
    m_widgetWasVisible = false;
    m_labelWasVisible = false;
}

void LongWidget::finalizeCapture()
{
    if (m_finishing)
        return;
    m_finishing = true;

    if (m_captureTimer)
        m_captureTimer->stop();
    if (m_settleTimer)
        m_settleTimer->stop();

    if (m_widget)
        m_widget->hide();
    if (m_label)
        m_label->hide();
    m_overlaysHidden = false;
    m_widgetWasVisible = false;
    m_labelWasVisible = false;

    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 60) {
        QApplication::processEvents(QEventLoop::AllEvents, 5);
        QThread::msleep(5);
    }

    const QImage image = screenshot();
    if (!image.isNull()) {
        m_lastThumb = makeThumb(image);
        m_queue.enqueue({image, m_preferDown});
    }
    m_queue.close();
}

void LongWidget::waitForWorker()
{
    if (m_thread == nullptr)
        return;

    QElapsedTimer timer;
    timer.start();
    while (!m_workerDone.load(std::memory_order_acquire) && timer.elapsed() < 15000) {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(5);
    }
    if (!m_workerDone.load(std::memory_order_acquire))
        qWarning() << "长截图后台线程处理超时";
}
