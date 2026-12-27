/**
 * @file MainWindow.cpp
 * @brief Primary Desktop GUI Application Window, Layouts & Async Worker Thread.
 *
 * PURPOSE & ARCHITECTURAL ROLE:
 *   Implements the core desktop user interface for ULWAI (`ulwai` and `ulw-ai-assistant`).
 *   Constructs the full visual layout including the conversation sidebar, chat view,
 *   engine/model pickers, prompt input box, and real-time status bar.
 *
 * KEY COMPONENTS & ARCHITECTURE:
 *   1. `AiWorker` (Asynchronous Threading):
 *      - Dedicated background `QThread` that executes `IApiClient::chatStream`.
 *      - Emits Qt signals (`tokenAvailable`, `finished`, `errorOccurred`) marshalled safely
 *        across thread boundaries onto the Qt event loop, preventing UI hangs during network I/O.
 *   2. `PromptInputEdit`:
 *      - Custom `QTextEdit` that intercepts `Enter` to submit prompts, and `Shift+Enter` / `Ctrl+Enter`
 *        for multiline authoring.
 *   3. Layout Composition:
 *      - Left: `SessionSidebar` collapsible tree displaying past conversations.
 *      - Top: Model selector dropdown, engine switcher, and sidebar toggle.
 *      - Center: `ChatBubbleView` rendering formatted HTML bubbles and code cards.
 *      - Bottom: Multiline prompt input, Send/Stop controls, and File Attachment button.
 *   4. Shell Execution Dialog:
 *      - When AI generates shell commands in Shell mode, presents a safety confirmation dialog
 *        showing the exact command before executing via `platform::executeCommand`.
 *   5. Memory Monitoring & Footprint Guarantee:
 *      - Real-time memory monitor in status bar reads process RSS to verify memory stays strictly <100MB.
 */

#include "ulwai/ui/MainWindow.hpp"
#include "ulwai/LocalQuerySolver.hpp"
#include "ulwai/WebSearchRag.hpp"
#include "ulwai/ui/UiStyles.hpp"
#include "ulwai/ui/SettingsDialog.hpp"
#include "ulwai/PollinationsClient.hpp"
#include "ulwai/Utils.hpp"
#include "ulwai/Platform.hpp"
#include "ulwai/Version.hpp"

#include <QApplication>
#include <QSplitter>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QFileDialog>
#include <QAbstractItemView>
#include <QMessageBox>
#include <QMenu>
#include <QClipboard>
#include <QDesktopServices>
#include <QUrl>
#include <QPainter>
#include <QPainterPath>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QStatusBar>
#include <QTimer>
#include <QKeyEvent>
#include <QDesktopServices>
#include <QUrl>
#include <QPointer>
#include <QScreen>
#include <QStyle>
#include <fstream>
#include <filesystem>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__linux__)
#include <unistd.h>
#include <malloc.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/task_info.h>
#endif

namespace ulwai::ui {

// ─── PromptInputEdit ──────────────────────────────────────────────────────────
PromptInputEdit::PromptInputEdit(QWidget* parent) : QTextEdit(parent) {
    setObjectName("promptInput");
    setPlaceholderText("Message ULWAI... (Press Enter to send, Shift+Enter for new line)");
    setFixedHeight(70);
}

void PromptInputEdit::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (event->modifiers() & Qt::ShiftModifier || event->modifiers() & Qt::ControlModifier) {
            QTextEdit::keyPressEvent(event);
        } else {
            emit sendRequested();
            event->accept();
            return;
        }
    } else {
        QTextEdit::keyPressEvent(event);
    }
}

// ─── PromptResizeHandle ───────────────────────────────────────────────────────
PromptResizeHandle::PromptResizeHandle(QWidget* parent) : QWidget(parent) {
    setFixedHeight(8);
    setCursor(Qt::SizeVerCursor);
    setToolTip("Drag up/down to resize prompt input (double-click to expand/collapse)");
    setAccessibleName("Resize Prompt Input");
}

void PromptResizeHandle::enterEvent(QEnterEvent* event) {
    hovered_ = true;
    update();
    QWidget::enterEvent(event);
}

void PromptResizeHandle::leaveEvent(QEvent* event) {
    hovered_ = false;
    update();
    QWidget::leaveEvent(event);
}

void PromptResizeHandle::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        dragging_ = true;
        lastGlobalY_ = event->globalPosition().toPoint().y();
        grabMouse();
        update();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void PromptResizeHandle::mouseMoveEvent(QMouseEvent* event) {
    if (dragging_) {
        const int curY = event->globalPosition().toPoint().y();
        const int delta = curY - lastGlobalY_;
        lastGlobalY_ = curY;
        if (delta != 0) {
            emit draggedBy(delta);
        }
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void PromptResizeHandle::mouseReleaseEvent(QMouseEvent* event) {
    if (dragging_ && event->button() == Qt::LeftButton) {
        dragging_ = false;
        releaseMouse();
        update();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void PromptResizeHandle::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        emit toggleExpandRequested();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void PromptResizeHandle::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QColor barColor = (dragging_ || hovered_) ? QColor("#10a37f") : QColor("#3f3f46");
    p.setPen(Qt::NoPen);
    p.setBrush(barColor);
    const int barW = 44;
    const int barH = 3;
    const int x = (width() - barW) / 2;
    const int y = (height() - barH) / 2;
    p.drawRoundedRect(QRectF(x, y, barW, barH), 1.5, 1.5);
}

// ─── AiWorker ─────────────────────────────────────────────────────────────────
AiWorker::AiWorker(std::shared_ptr<IApiClient> client,
                   std::vector<ChatMessage> messages,
                   std::string systemPrompt,
                   bool streamOutput,
                   bool webSearch,
                   std::string webProvider,
                   std::string webQuery,
                   std::string manualContext,
                   bool appendSources,
                   QObject* parent)
    : QThread(parent),
      client_(std::move(client)),
      messages_(std::move(messages)),
      systemPrompt_(std::move(systemPrompt)),
      streamOutput_(streamOutput),
      webSearch_(webSearch),
      webProvider_(std::move(webProvider)),
      webQuery_(std::move(webQuery)),
      manualContext_(std::move(manualContext)),
      appendSources_(appendSources) {}

void AiWorker::cancel() {
    cancelled_ = true;
}

void AiWorker::run() {
    if (!client_) {
        if (!cancelled_) {
            emit finished("", "Client not initialized");
        }
        return;
    }

    struct CancelFlagReset {
        IApiClient* c;
        ~CancelFlagReset() { if (c) c->setCancelFlag(nullptr); }
    } resetGuard{client_.get()};

    client_->setCancelFlag(&cancelled_);

    auto onToken = [this](std::string_view token) {
        if (!cancelled_) {
            emit tokenReceived(QString::fromUtf8(token.data(), static_cast<int>(token.size())));
        }
    };

    try {
        std::string effectiveSys = systemPrompt_;
        std::string sourcesFooter;
        if (!manualContext_.empty() && !cancelled_) {
            emit statusChanged("Ranking pasted browser context (BM25)...");
            auto manualRes = rag::runManualContextRag(webQuery_, manualContext_, {}, &cancelled_);
            manualContext_.clear(); // Release buffer immediately
            std::string().swap(manualContext_);
            if (cancelled_) return;
            if (manualRes.ok) {
                if (!effectiveSys.empty()) effectiveSys += "\n\n";
                effectiveSys += manualRes.contextPrompt;
                if (appendSources_ && !manualRes.sourcesMarkdown.empty()) {
                    sourcesFooter += manualRes.sourcesMarkdown;
                }
                emit statusChanged(QString("Using %1 context...").arg(QString::fromStdString(manualRes.provider)));
            } else if (!manualRes.error.empty()) {
                emit statusChanged(QString("Context skipped: %1").arg(QString::fromStdString(manualRes.error)));
            }
        } else if (webSearch_ && !webQuery_.empty() && !cancelled_) {
            rag::WebSearchOptions opts;
            opts.provider = rag::parseSearchProvider(webProvider_);
            emit statusChanged(QString("Searching via %1...").arg(
                QString::fromUtf8(rag::searchProviderLabel(opts.provider).data(),
                                  static_cast<int>(rag::searchProviderLabel(opts.provider).size()))));
            auto ragRes = rag::runWebSearchRag(webQuery_, opts, &cancelled_);
            if (cancelled_) return;
            if (ragRes.ok) {
                if (!effectiveSys.empty()) effectiveSys += "\n\n";
                effectiveSys += ragRes.contextPrompt;
                if (appendSources_) {
                    sourcesFooter = ragRes.sourcesMarkdown;
                }
                emit statusChanged(QString("Using %1 source(s) via %2...")
                                       .arg(ragRes.citedSources.size())
                                       .arg(QString::fromStdString(ragRes.provider)));
            } else if (!ragRes.error.empty()) {
                emit statusChanged(QString("Web search skipped: %1").arg(QString::fromStdString(ragRes.error)));
            }
        }

        std::string full = streamOutput_
            ? client_->chat(messages_, effectiveSys, onToken)
            : client_->chat(messages_, effectiveSys, nullptr);
        if (!cancelled_) {
            if (!sourcesFooter.empty()) {
                if (streamOutput_) {
                    emit tokenReceived(QString::fromStdString(sourcesFooter));
                }
                full += sourcesFooter;
            }
            emit finished(QString::fromStdString(full), "");
        }
    } catch (const std::exception& e) {
        if (!cancelled_) {
            emit finished("", QString::fromStdString(e.what()));
        }
    }
}

// ─── UpdateCheckWorker ────────────────────────────────────────────────────────
UpdateCheckWorker::UpdateCheckWorker(long timeoutSeconds, QObject* parent)
    : QThread(parent), timeoutSeconds_(timeoutSeconds) {}

void UpdateCheckWorker::run() {
    auto res = ulwai::utils::checkForUpdatesOnline(timeoutSeconds_, &cancelled_);
    if (!cancelled_.load(std::memory_order_relaxed)) {
        emit checkFinished(res);
    }
}

namespace {
enum class UiIconKind {
    Refresh,
    Info,
    Globe,
    ExternalLink,
    Clipboard,
    Paperclip,
    Bolt,
    ExpandVert,
    CollapseVert
};

QIcon makeVectorIcon(UiIconKind kind, const QColor& color = QColor("#d4d4d8"), int px = 22) {
    QPixmap pm(px, px);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(color, std::max(1.7, px / 11.5), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    const qreal s = px;
    switch (kind) {
        case UiIconKind::Refresh: {
            QRectF arc(s * 0.14, s * 0.14, s * 0.72, s * 0.72);
            p.drawArc(arc, 40 * 16, 285 * 16);
            QPolygonF head;
            head << QPointF(s * 0.84, s * 0.17) << QPointF(s * 0.84, s * 0.39) << QPointF(s * 0.62, s * 0.35);
            p.drawPolyline(head);
            break;
        }
        case UiIconKind::Info: {
            p.drawEllipse(QRectF(s * 0.12, s * 0.12, s * 0.76, s * 0.76));
            p.drawLine(QPointF(s * 0.50, s * 0.45), QPointF(s * 0.50, s * 0.72));
            p.setBrush(color);
            p.setPen(Qt::NoPen);
            p.drawEllipse(QPointF(s * 0.50, s * 0.30), s * 0.06, s * 0.06);
            break;
        }
        case UiIconKind::Globe: {
            p.drawEllipse(QRectF(s * 0.12, s * 0.12, s * 0.76, s * 0.76));
            p.drawEllipse(QRectF(s * 0.32, s * 0.12, s * 0.36, s * 0.76));
            p.drawLine(QPointF(s * 0.14, s * 0.50), QPointF(s * 0.86, s * 0.50));
            break;
        }
        case UiIconKind::ExternalLink: {
            QPolygonF box;
            box << QPointF(s * 0.46, s * 0.20) << QPointF(s * 0.16, s * 0.20)
                << QPointF(s * 0.16, s * 0.84) << QPointF(s * 0.80, s * 0.84)
                << QPointF(s * 0.80, s * 0.54);
            p.drawPolyline(box);
            p.drawLine(QPointF(s * 0.44, s * 0.56), QPointF(s * 0.85, s * 0.15));
            QPolygonF head;
            head << QPointF(s * 0.60, s * 0.15) << QPointF(s * 0.85, s * 0.15) << QPointF(s * 0.85, s * 0.40);
            p.drawPolyline(head);
            break;
        }
        case UiIconKind::Clipboard: {
            p.drawRoundedRect(QRectF(s * 0.20, s * 0.22, s * 0.60, s * 0.66), 2.2, 2.2);
            p.drawRoundedRect(QRectF(s * 0.34, s * 0.11, s * 0.32, s * 0.17), 1.6, 1.6);
            p.drawLine(QPointF(s * 0.33, s * 0.50), QPointF(s * 0.67, s * 0.50));
            p.drawLine(QPointF(s * 0.33, s * 0.67), QPointF(s * 0.60, s * 0.67));
            break;
        }
        case UiIconKind::Paperclip: {
            QPainterPath path;
            path.moveTo(s * 0.70, s * 0.39);
            path.lineTo(s * 0.39, s * 0.71);
            path.quadTo(s * 0.25, s * 0.85, s * 0.17, s * 0.73);
            path.quadTo(s * 0.10, s * 0.61, s * 0.24, s * 0.47);
            path.lineTo(s * 0.57, s * 0.15);
            path.quadTo(s * 0.70, s * 0.03, s * 0.82, s * 0.15);
            path.quadTo(s * 0.93, s * 0.27, s * 0.79, s * 0.41);
            path.lineTo(s * 0.46, s * 0.73);
            p.drawPath(path);
            break;
        }
        case UiIconKind::Bolt: {
            QPolygonF bolt;
            bolt << QPointF(s * 0.58, s * 0.10)
                 << QPointF(s * 0.22, s * 0.54)
                 << QPointF(s * 0.49, s * 0.54)
                 << QPointF(s * 0.40, s * 0.90)
                 << QPointF(s * 0.78, s * 0.44)
                 << QPointF(s * 0.51, s * 0.44);
            p.drawPolygon(bolt);
            break;
        }
        case UiIconKind::ExpandVert: {
            p.drawLine(QPointF(s * 0.50, s * 0.14), QPointF(s * 0.50, s * 0.86));
            QPolygonF top, bot;
            top << QPointF(s * 0.28, s * 0.34) << QPointF(s * 0.50, s * 0.12) << QPointF(s * 0.72, s * 0.34);
            bot << QPointF(s * 0.28, s * 0.66) << QPointF(s * 0.50, s * 0.88) << QPointF(s * 0.72, s * 0.66);
            p.drawPolyline(top);
            p.drawPolyline(bot);
            break;
        }
        case UiIconKind::CollapseVert: {
            QPolygonF top, bot;
            top << QPointF(s * 0.28, s * 0.18) << QPointF(s * 0.50, s * 0.40) << QPointF(s * 0.72, s * 0.18);
            bot << QPointF(s * 0.28, s * 0.82) << QPointF(s * 0.50, s * 0.60) << QPointF(s * 0.72, s * 0.82);
            p.drawPolyline(top);
            p.drawPolyline(bot);
            p.drawLine(QPointF(s * 0.22, s * 0.50), QPointF(s * 0.78, s * 0.50));
            break;
        }
    }
    return QIcon(pm);
}

void applyComboArrowPalette(QComboBox* combo) {
    if (!combo) return;
    QPalette pal = combo->palette();
    pal.setColor(QPalette::Active, QPalette::ButtonText, QColor("#d4d4d8"));
    pal.setColor(QPalette::Inactive, QPalette::ButtonText, QColor("#d4d4d8"));
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, QColor("#6b7280"));
    combo->setPalette(pal);
}

void fitComboBoxWidth(QComboBox* combo, int fontPx, int minPx, int maxPx) {
    if (!combo) return;
    applyComboArrowPalette(combo);
    QFont f = combo->font();
    f.setPixelSize(fontPx);
    const QFontMetrics fm(f);
    int widest = 0;
    for (int i = 0; i < combo->count(); ++i) {
        widest = std::max(widest, fm.horizontalAdvance(combo->itemText(i)));
    }
    if (combo->isEditable()) {
        widest = std::max(widest, fm.horizontalAdvance(combo->currentText()));
    }
    const int extra = scalePx(76, fontPx);
    const int clampedMin = std::min(minPx, maxPx);
    const int target = std::clamp(widest + extra, clampedMin, maxPx);
    combo->setFixedWidth(target);
    if (auto* v = combo->view()) {
        v->setMinimumWidth(std::max(target, widest + scalePx(52, fontPx)));
    }
    combo->updateGeometry();
}

std::filesystem::path resolveResourcePath(const std::string& relativePath) {
    if (std::filesystem::exists(relativePath)) {
        return relativePath;
    }
    const QString appDir = QCoreApplication::applicationDirPath();
    std::vector<std::filesystem::path> candidates = {
        std::filesystem::path(appDir.toStdString()) / relativePath,
        std::filesystem::path(appDir.toStdString()) / ".." / relativePath,
        std::filesystem::path(appDir.toStdString()) / ".." / "Resources" / relativePath,
        std::filesystem::path(appDir.toStdString()) / ".." / "share" / "ulwai" / relativePath,
    };
    for (const auto& c : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(c, ec) && !ec) {
            return c;
        }
    }
    return {};
}
} // namespace

// ─── MainWindow ───────────────────────────────────────────────────────────────
MainWindow::MainWindow(Config& config, ConversationManager& conversation, QWidget* parent)
    : QMainWindow(parent), config_(config), conversation_(conversation)
{
    QString ver = QString::fromUtf8(ulwai::getVersion().data(), static_cast<int>(ulwai::getVersion().size()));
    setWindowTitle(QString::fromStdString(config_.app_name) + " v" + ver + " – Ultra-Lightweight AI Assistant");
    if (auto iconPath = resolveResourcePath("resources/icons/ulwai.ico"); !iconPath.empty()) {
        setWindowIcon(QIcon(QString::fromStdString(iconPath.string())));
    } else if (auto pngPath = resolveResourcePath("resources/icons/ulwai-icon-128.png"); !pngPath.empty()) {
        setWindowIcon(QIcon(QString::fromStdString(pngPath.string())));
    }
    resize(1000, 700);

    zoomSaveTimer_ = new QTimer(this);
    zoomSaveTimer_->setSingleShot(true);
    connect(zoomSaveTimer_, &QTimer::timeout, this, [this]() {
        (void)config_.save();
    });

    shellFlushTimer_ = new QTimer(this);
    shellFlushTimer_->setInterval(60);
    connect(shellFlushTimer_, &QTimer::timeout, this, &MainWindow::flushShellOutputLive);

    setupUi();
    chatView_->setSortLatestFirst(config_.chat_sort_latest_first);
    applyZoom(config_.font_size, true);
    refreshActiveSessionView();

    qApp->installEventFilter(this);

    // Periodic memory usage updater
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &MainWindow::updateMemoryUsageLabel);
    timer->start(2000);
    updateMemoryUsageLabel();

    // Check for updates asynchronously in background after window initializes
    QTimer::singleShot(2500, this, [this]() {
        checkUpdatesAsync(true);
    });
}

MainWindow::~MainWindow() {
    stopActiveShellProcess();
    if (currentWorker_) {
        disconnect(currentWorker_, nullptr, this, nullptr);
        currentWorker_->cancel();
        if (currentWorker_->isRunning()) {
            currentWorker_->wait(5000);
        }
        currentWorker_ = nullptr;
    }
    if (updateWorker_) {
        disconnect(updateWorker_, nullptr, this, nullptr);
        updateWorker_->cancel();
        if (updateWorker_->isRunning()) {
            updateWorker_->wait(5000);
        }
        updateWorker_ = nullptr;
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Wheel) {
        auto* wheelEvent = static_cast<QWheelEvent*>(event);
        if (wheelEvent->modifiers() & Qt::ControlModifier) {
            zoomDeltaAccumulator_ += wheelEvent->angleDelta().y();
            if (std::abs(zoomDeltaAccumulator_) >= 120) {
                int steps = zoomDeltaAccumulator_ / 120;
                zoomDeltaAccumulator_ %= 120;
                applyZoom(config_.font_size + steps, false);
            }
            wheelEvent->accept();
            return true;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::applyZoom(int newSize, bool refreshFullStyle) {
    int clamped = std::clamp(newSize, 9, 32);
    if (!refreshFullStyle && clamped == config_.font_size) {
        return;
    }
    config_.font_size = clamped;

    // Always re-apply the unified stylesheet so header, search, buttons, combos,
    // mode radios, status bar, sidebar, and chat all zoom in exact proportion.
    setStyleSheet(QString::fromStdString(getDarkAppStylesheet(clamped)));

    if (topBarLogo_ && !topBarLogoSource_.isNull()) {
        const int logoH = std::clamp(scalePx(40, clamped), 28, 46);
        topBarLogo_->setPixmap(topBarLogoSource_.scaledToHeight(logoH, Qt::SmoothTransformation));
        topBarLogo_->updateGeometry();
    }
    if (topBarLayout_) {
        const int mH = std::min(scalePx(12, clamped), 16);
        const int mV = std::min(scalePx(4, clamped), 8);
        topBarLayout_->setContentsMargins(mH, mV, mH, mV);
    }
    if (engineSelector_) {
        fitComboBoxWidth(engineSelector_, clamped, 175, 295);
    }
    if (modelSelector_) {
        fitComboBoxWidth(modelSelector_, clamped, 200, 420);
        modelSelector_->setToolTip(modelSelector_->currentText());
    }
    if (webSourceCombo_) {
        fitComboBoxWidth(webSourceCombo_, clamped, 165, 260);
        webSourceCombo_->setToolTip("Web Search source: " + webSourceCombo_->currentText() +
                                    " — Auto uses TAVILY_API_KEY / SEARXNG_URL if set, otherwise runs DuckDuckGo + Wikipedia + Stack Overflow in parallel.");
    }
    if (searchInput_) {
        searchInput_->setMinimumWidth(80);
        searchInput_->setMaximumWidth(std::min(scalePx(200, clamped), 220));
        searchInput_->updateGeometry();
    }
    const int iconBtnSz = std::clamp(scalePx(34, clamped), 30, 44);
    const QSize iconGlyphSz(std::clamp(scalePx(20, clamped), 18, 26),
                            std::clamp(scalePx(20, clamped), 18, 26));
    if (searchBtn_) searchBtn_->setFixedSize(iconBtnSz, iconBtnSz);
    if (searchCaseBtn_) searchCaseBtn_->setFixedSize(iconBtnSz, iconBtnSz);
    if (searchWholeWordBtn_) searchWholeWordBtn_->setFixedSize(iconBtnSz, iconBtnSz);
    if (searchRegexBtn_) searchRegexBtn_->setFixedSize(iconBtnSz, iconBtnSz);
    if (refreshLayoutBtn_) {
        refreshLayoutBtn_->setFixedSize(iconBtnSz, iconBtnSz);
        refreshLayoutBtn_->setIconSize(iconGlyphSz);
    }
    if (aboutBtn_) {
        aboutBtn_->setFixedSize(iconBtnSz, iconBtnSz);
        aboutBtn_->setIconSize(iconGlyphSz);
    }
    if (browserBtn_) {
        browserBtn_->setFixedSize(iconBtnSz, iconBtnSz);
        browserBtn_->setIconSize(iconGlyphSz);
    }
    if (pasteCtxBtn_) {
        pasteCtxBtn_->setFixedSize(iconBtnSz, iconBtnSz);
        pasteCtxBtn_->setIconSize(iconGlyphSz);
    }
    if (attachBtn_) {
        attachBtn_->setFixedSize(iconBtnSz, iconBtnSz);
        attachBtn_->setIconSize(iconGlyphSz);
    }
    if (quickTasksBtn_) {
        quickTasksBtn_->setFixedSize(iconBtnSz, iconBtnSz);
        quickTasksBtn_->setIconSize(iconGlyphSz);
    }
    if (expandPromptBtn_) {
        expandPromptBtn_->setFixedSize(iconBtnSz, iconBtnSz);
        expandPromptBtn_->setIconSize(iconGlyphSz);
    }
    if (emptyQuickTasksBtn_) {
        emptyQuickTasksBtn_->setIconSize(QSize(std::clamp(scalePx(18, clamped), 15, 24),
                                               std::clamp(scalePx(18, clamped), 15, 24)));
        emptyQuickTasksBtn_->setFixedHeight(std::clamp(scalePx(38, clamped), 32, 50));
        QFont btnFont = emptyQuickTasksBtn_->font();
        btnFont.setPixelSize(scalePx(14, clamped));
        emptyQuickTasksBtn_->setFont(btnFont);
    }
    if (welcomeTitleLbl_) {
        welcomeTitleLbl_->setStyleSheet(QString("font-size: %1px; font-weight: 700; color: #f4f4f5; background: transparent; border: none;")
                                            .arg(scalePx(24, clamped)));
    }
    if (welcomeSubLbl_) {
        welcomeSubLbl_->setStyleSheet(QString("font-size: %1px; color: #a1a1aa; background: transparent; border: none;")
                                          .arg(scalePx(14, clamped)));
    }
    if (welcomeTipLbl_) {
        welcomeTipLbl_->setStyleSheet(QString("font-size: %1px; color: #71717a; background: transparent; border: none;")
                                          .arg(std::max(10, scalePx(11, clamped))));
    }
    if (webSearchCheckBox_) {
        webSearchCheckBox_->setIconSize(iconGlyphSz);
    }
    if (removeAttachmentBtn_) removeAttachmentBtn_->setFixedSize(iconBtnSz, iconBtnSz);
    const int actionBtnH = std::clamp(scalePx(36, clamped), 30, 48);
    if (sendBtn_) sendBtn_->setFixedHeight(actionBtnH);
    if (stopBtn_) stopBtn_->setFixedHeight(actionBtnH);

    if (sidebar_) {
        sidebar_->updateFontSize(clamped);
    }
    if (chatView_) {
        chatView_->setFontSize(clamped);
        chatView_->updateGeometry();
    }
    if (promptInput_) {
        QFont inputFont = promptInput_->font();
        inputFont.setPixelSize(scalePx(14, clamped));
        promptInput_->setFont(inputFont);
        const int baseH = std::clamp(scalePx(70, clamped), 56, 120);
        if (promptInputCustomHeight_ > 0) {
            setPromptInputHeight(promptInputCustomHeight_);
        } else {
            promptInput_->setFixedHeight(baseH);
        }
        promptInput_->updateGeometry();
    }

    refreshUiLayout();
    // Re-run once after Qt finishes polishing the newly applied stylesheet
    QTimer::singleShot(0, this, &MainWindow::refreshUiLayout);

    if (zoomSaveTimer_) {
        zoomSaveTimer_->start(500);
    }
    statusBar()->showMessage(QString("Zoom: %1px (%2%) — Ctrl+Scroll or Ctrl++/Ctrl- to adjust")
                                 .arg(clamped)
                                 .arg(std::lround(clamped * 100.0 / 13.0)), 1500);
}

void MainWindow::refreshUiLayout() {
    if (auto* cw = centralWidget()) {
        const auto layouts = cw->findChildren<QLayout*>();
        for (auto* l : layouts) {
            l->invalidate();
            l->activate();
        }
        const auto splitters = cw->findChildren<QSplitter*>();
        for (auto* s : splitters) {
            s->refresh();
            s->updateGeometry();
        }
        if (auto* rootL = cw->layout()) {
            rootL->invalidate();
            rootL->activate();
        }
        cw->updateGeometry();
        cw->update();
    }
    if (auto* winL = layout()) {
        winL->invalidate();
        winL->activate();
    }
    if (auto* sb = statusBar()) {
        sb->updateGeometry();
        sb->update();
    }
    update();
}

void MainWindow::setupUi() {
    auto* centralWidget = new QWidget(this);
    setCentralWidget(centralWidget);
    auto* rootLayout = new QVBoxLayout(centralWidget);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // Top Header Bar
    topBar_ = new QWidget(this);
    topBar_->setObjectName("topBar");
    topBarLayout_ = new QHBoxLayout(topBar_);
    topBarLayout_->setContentsMargins(12, 4, 12, 4);

    topBarLogo_ = new QLabel(topBar_);
    topBarLogo_->setObjectName("topBarLogo");
    bool logoLoaded = false;
    if (auto svgPath = resolveResourcePath("resources/icons/ulwai-logo.svg"); !svgPath.empty()) {
        QPixmap logoPix(QString::fromStdString(svgPath.string()));
        if (!logoPix.isNull()) {
            topBarLogoSource_ = logoPix;
            topBarLogo_->setPixmap(topBarLogoSource_.scaledToHeight(scalePx(40, config_.font_size), Qt::SmoothTransformation));
            logoLoaded = true;
        }
    }
    if (!logoLoaded) {
        if (auto pngPath = resolveResourcePath("resources/icons/ulwai-logo.png"); !pngPath.empty()) {
            QPixmap logoPix(QString::fromStdString(pngPath.string()));
            if (!logoPix.isNull()) {
                topBarLogoSource_ = logoPix;
                topBarLogo_->setPixmap(topBarLogoSource_.scaledToHeight(scalePx(40, config_.font_size), Qt::SmoothTransformation));
                logoLoaded = true;
            }
        }
    }
    if (!logoLoaded) {
        topBarLogo_->setText("<b>ULWAI</b> <span style='color:#10a37f;'>AI ASSISTANT</span>");
    }
    topBarLayout_->addWidget(topBarLogo_);

    topBarLayout_->addSpacing(20);

    topBarLayout_->addWidget(new QLabel("Engine:", topBar_));
    engineSelector_ = new QComboBox(topBar_);
    engineSelector_->setAccessibleName("AI Engine Selector");
    engineSelector_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    engineSelector_->addItem("Pollinations (Free AI)", "pollinations");
    engineSelector_->addItem("DuckDuckGo (Facts)", "duckduckgo");
    engineSelector_->addItem("Ollama (Local)", "ollama");
    engineSelector_->addItem("OpenAI (Cloud)", "openai");
    engineSelector_->addItem("OpenRouter", "openrouter");
    engineSelector_->addItem("Google Gemini (AI Studio)", "gemini");
    engineSelector_->addItem("Groq (Fast Free Tier)", "groq");

    int idx = engineSelector_->findData(QString::fromStdString(config_.default_engine));
    if (idx >= 0) engineSelector_->setCurrentIndex(idx);
    connect(engineSelector_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onEngineChanged);
    topBarLayout_->addWidget(engineSelector_);

    topBarLayout_->addSpacing(10);
    topBarLayout_->addWidget(new QLabel("Model:", topBar_));
    modelSelector_ = new QComboBox(topBar_);
    modelSelector_->setAccessibleName("AI Model Selector");
    modelSelector_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    connect(modelSelector_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onModelChanged);
    connect(modelSelector_, &QComboBox::editTextChanged, this, [this](const QString& text) {
        if (!modelSelector_->isEditable() || text.trimmed().isEmpty()) return;
        const std::string modelName = text.trimmed().toStdString();
        if (config_.default_engine == "openai") config_.openai.model = modelName;
        else if (config_.default_engine == "ollama") config_.ollama.model = modelName;
        else if (config_.default_engine == "openrouter") config_.openrouter.model = modelName;
        else if (config_.default_engine == "gemini") config_.gemini.model = modelName;
        else if (config_.default_engine == "groq") config_.groq.model = modelName;
        if (zoomSaveTimer_) zoomSaveTimer_->start(500);
    });
    topBarLayout_->addWidget(modelSelector_);

    // Search Box & Filters (just after Model input on top right)
    topBarLayout_->addSpacing(16);

    auto* searchContainer = new QWidget(topBar_);
    auto* searchLayout = new QHBoxLayout(searchContainer);
    searchLayout->setContentsMargins(0, 0, 0, 0);
    searchLayout->setSpacing(4);

    searchInput_ = new QLineEdit(searchContainer);
    searchInput_->setObjectName("titleSearchInput");
    searchInput_->setPlaceholderText("Search titles...");
    searchInput_->setClearButtonEnabled(true);
    searchInput_->setMinimumWidth(140);
    searchInput_->setMaximumWidth(200);
    connect(searchInput_, &QLineEdit::textChanged, this, &MainWindow::onSearchTriggered);
    connect(searchInput_, &QLineEdit::returnPressed, this, &MainWindow::onSearchTriggered);
    searchLayout->addWidget(searchInput_);

    searchBtn_ = new QPushButton("🔍", searchContainer);
    searchBtn_->setObjectName("searchBtn");
    searchBtn_->setFixedSize(34, 34);
    searchBtn_->setToolTip("Search chat titles (Enter)");
    connect(searchBtn_, &QPushButton::clicked, this, &MainWindow::onSearchTriggered);
    searchLayout->addWidget(searchBtn_);

    searchCaseBtn_ = new QPushButton("Aa", searchContainer);
    searchCaseBtn_->setObjectName("searchCaseBtn");
    searchCaseBtn_->setCheckable(true);
    searchCaseBtn_->setFixedSize(34, 34);
    searchCaseBtn_->setToolTip("Match Case (Case Sensitive)");
    connect(searchCaseBtn_, &QPushButton::toggled, this, &MainWindow::onSearchTriggered);
    searchLayout->addWidget(searchCaseBtn_);

    searchWholeWordBtn_ = new QPushButton("W", searchContainer);
    searchWholeWordBtn_->setObjectName("searchWholeWordBtn");
    searchWholeWordBtn_->setCheckable(true);
    searchWholeWordBtn_->setFixedSize(34, 34);
    searchWholeWordBtn_->setToolTip("Match Whole Word");
    connect(searchWholeWordBtn_, &QPushButton::toggled, this, &MainWindow::onSearchTriggered);
    searchLayout->addWidget(searchWholeWordBtn_);

    searchRegexBtn_ = new QPushButton(".*", searchContainer);
    searchRegexBtn_->setObjectName("searchRegexBtn");
    searchRegexBtn_->setCheckable(true);
    searchRegexBtn_->setFixedSize(34, 34);
    searchRegexBtn_->setToolTip("Use Regular Expression");
    connect(searchRegexBtn_, &QPushButton::toggled, this, &MainWindow::onSearchTriggered);
    searchLayout->addWidget(searchRegexBtn_);

    topBarLayout_->addWidget(searchContainer);

    // Initial populate of modelSelector_ without overwriting config.json on startup
    engineSelector_->blockSignals(true);
    onEngineChanged(engineSelector_->currentIndex());
    engineSelector_->blockSignals(false);
    fitComboBoxWidth(engineSelector_, config_.font_size, 175, 295);
    fitComboBoxWidth(modelSelector_, config_.font_size, 200, 420);

    topBarLayout_->addStretch();

    memoryLabel_ = new QLabel("RAM: -- MB", topBar_);
    memoryLabel_->setObjectName("memoryBadge");
    memoryLabel_->setProperty("level", "ok");
    memoryLabel_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    topBarLayout_->addWidget(memoryLabel_);

    topBarLayout_->addSpacing(6);

    refreshLayoutBtn_ = new QPushButton(topBar_);
    refreshLayoutBtn_->setIcon(makeVectorIcon(UiIconKind::Refresh, QColor("#d4d4d8"), 24));
    refreshLayoutBtn_->setIconSize(QSize(20, 20));
    refreshLayoutBtn_->setObjectName("compactIconBtn");
    refreshLayoutBtn_->setAccessibleName("Refresh Layout");
    refreshLayoutBtn_->setFixedSize(34, 34);
    refreshLayoutBtn_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    refreshLayoutBtn_->setToolTip("Refresh UI layout (fixes spacing after large zoom changes)");
    connect(refreshLayoutBtn_, &QPushButton::clicked, this, [this]() {
        refreshUiLayout();
        statusBar()->showMessage("Layout refreshed.", 1500);
    });
    topBarLayout_->addWidget(refreshLayoutBtn_);

    topBarLayout_->addSpacing(4);

    aboutBtn_ = new QPushButton(topBar_);
    aboutBtn_->setIcon(makeVectorIcon(UiIconKind::Info, QColor("#e4e4e7"), 24));
    aboutBtn_->setIconSize(QSize(20, 20));
    aboutBtn_->setObjectName("aboutTopBtn");
    aboutBtn_->setAccessibleName("About");
    aboutBtn_->setFixedSize(34, 34);
    aboutBtn_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    aboutBtn_->setToolTip("About ULWAI AI Assistant & EG1");
    connect(aboutBtn_, &QPushButton::clicked, this, &MainWindow::onAboutRequested);
    topBarLayout_->addWidget(aboutBtn_);

    rootLayout->addWidget(topBar_);

    // Main Splitter (Sidebar + Chat Area)
    auto* splitter = new QSplitter(Qt::Horizontal, this);

    sidebar_ = new SessionSidebar(conversation_, splitter);
    connect(sidebar_, &SessionSidebar::sessionSelected, this, &MainWindow::onSessionSelected);
    connect(sidebar_, &SessionSidebar::newChatRequested, this, &MainWindow::onNewChatRequested);
    connect(sidebar_, &SessionSidebar::settingsRequested, this, &MainWindow::onSettingsRequested);
    connect(sidebar_, &SessionSidebar::exportRequested, this, &MainWindow::onExportRequested);
    splitter->addWidget(sidebar_);

    auto* chatContainer = new QWidget(splitter);
    auto* chatLayout = new QVBoxLayout(chatContainer);
    chatLayout->setContentsMargins(0, 0, 0, 0);
    chatLayout->setSpacing(0);

    chatView_ = new ChatBubbleView(chatContainer);
    connect(chatView_, &ChatBubbleView::shellCommandConfirmed, this, &MainWindow::onShellCommandConfirmed);
    connect(chatView_, &ChatBubbleView::shellOpenInTerminalRequested, this, &MainWindow::onShellOpenInTerminalRequested);
    connect(chatView_, &ChatBubbleView::shellFixWithAiRequested, this, &MainWindow::onShellFixWithAiRequested);
    connect(chatView_, &ChatBubbleView::codeCopied, this, [this](const QString& snippet) {
        int lines = snippet.count('\n') + 1;
        statusBar()->showMessage(QString("✔ Copied %1 line%2 of code to clipboard!")
                                     .arg(lines)
                                     .arg(lines > 1 ? "s" : ""), 3000);
    });
    chatStack_ = new QStackedWidget(chatContainer);

    // Page 0: Centered empty-chat welcome hero with Quick Tasks pill right in the middle
    emptyQuickTasksBar_ = new QWidget(chatStack_);
    emptyQuickTasksBar_->setObjectName("emptyQuickTasksBar");
    emptyQuickTasksBar_->setStyleSheet("QWidget#emptyQuickTasksBar { background-color: #141417; }");
    auto* heroLayout = new QVBoxLayout(emptyQuickTasksBar_);
    heroLayout->setContentsMargins(24, 24, 24, 24);
    heroLayout->setSpacing(12);
    heroLayout->addStretch(2);

    welcomeTitleLbl_ = new QLabel("How can I help you today?", emptyQuickTasksBar_);
    welcomeTitleLbl_->setAlignment(Qt::AlignCenter);
    heroLayout->addWidget(welcomeTitleLbl_);

    welcomeSubLbl_ = new QLabel("ULWAI is an ultra-lightweight native C++20 AI assistant (~40–90 MB typical RAM).", emptyQuickTasksBar_);
    welcomeSubLbl_->setAlignment(Qt::AlignCenter);
    welcomeSubLbl_->setWordWrap(true);
    heroLayout->addWidget(welcomeSubLbl_);

    welcomeTipLbl_ = new QLabel("Tip: Use Ctrl + Mouse Scroll to zoom in/out.", emptyQuickTasksBar_);
    welcomeTipLbl_->setAlignment(Qt::AlignCenter);
    heroLayout->addWidget(welcomeTipLbl_);

    heroLayout->addSpacing(12);

    auto* emptyBarRow = new QHBoxLayout();
    emptyBarRow->addStretch();
    emptyQuickTasksBtn_ = new QPushButton("Quick Tasks  ▾", emptyQuickTasksBar_);
    emptyQuickTasksBtn_->setObjectName("compactIconBtn");
    emptyQuickTasksBtn_->setIcon(makeVectorIcon(UiIconKind::Bolt, QColor("#10a37f"), 24));
    emptyQuickTasksBtn_->setIconSize(QSize(18, 18));
    emptyQuickTasksBtn_->setFixedHeight(38);
    emptyQuickTasksBtn_->setCursor(Qt::PointingHandCursor);
    emptyQuickTasksBtn_->setToolTip("Browse offline local tasks, AI Shell tasks, Python stdlib prompts, and 62 ready-made prompts");
    emptyQuickTasksBtn_->setStyleSheet(
        "QPushButton { padding: 6px 20px; border: 1px solid #3f3f46; border-radius: 19px; background-color: #202026; color: #f4f4f5; font-weight: 600; }"
        "QPushButton:hover { border-color: #10a37f; background-color: #27272a; }");
    connect(emptyQuickTasksBtn_, &QPushButton::clicked, this, [this]() {
        onQuickTasksMenuRequested(emptyQuickTasksBtn_);
    });
    emptyBarRow->addWidget(emptyQuickTasksBtn_);
    emptyBarRow->addStretch();
    heroLayout->addLayout(emptyBarRow);

    heroLayout->addStretch(3);

    chatStack_->addWidget(emptyQuickTasksBar_);
    chatStack_->addWidget(chatView_);
    chatLayout->addWidget(chatStack_, 1);

    // Keyboard Shortcuts for Font Zoom (Scales both left sidebar and right chat)
    auto* zoomInAct = new QAction(this);
    zoomInAct->setShortcuts({QKeySequence::ZoomIn, QKeySequence(Qt::CTRL | Qt::Key_Equal)});
    connect(zoomInAct, &QAction::triggered, this, [this]() { applyZoom(config_.font_size + 1, false); });
    addAction(zoomInAct);

    auto* zoomOutAct = new QAction(this);
    zoomOutAct->setShortcut(QKeySequence::ZoomOut);
    connect(zoomOutAct, &QAction::triggered, this, [this]() { applyZoom(config_.font_size - 1, false); });
    addAction(zoomOutAct);

    auto* zoomResetAct = new QAction(this);
    zoomResetAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
    connect(zoomResetAct, &QAction::triggered, this, [this]() { applyZoom(13, false); });
    addAction(zoomResetAct);

    // Standard keyboard accessibility shortcuts
    auto* newChatAct = new QAction(this);
    newChatAct->setShortcut(QKeySequence::New);
    connect(newChatAct, &QAction::triggered, this, &MainWindow::onNewChatRequested);
    addAction(newChatAct);

    auto* searchAct = new QAction(this);
    searchAct->setShortcut(QKeySequence::Find);
    connect(searchAct, &QAction::triggered, this, [this]() {
        if (searchInput_) {
            searchInput_->setFocus();
            searchInput_->selectAll();
        }
    });
    addAction(searchAct);

    auto* settingsAct = new QAction(this);
    settingsAct->setShortcut(QKeySequence::Preferences);
    connect(settingsAct, &QAction::triggered, this, &MainWindow::onSettingsRequested);
    addAction(settingsAct);

    auto* stopAct = new QAction(this);
    stopAct->setShortcut(QKeySequence(Qt::Key_Escape));
    connect(stopAct, &QAction::triggered, this, [this]() {
        if (isGenerating_ || activeShellProcess_) onStopClicked();
    });
    addAction(stopAct);

    // Bottom Input Box
    auto* inputContainer = new QWidget(chatContainer);
    inputContainer->setObjectName("inputContainer");
    auto* inputLayout = new QVBoxLayout(inputContainer);
    inputLayout->setContentsMargins(16, 8, 16, 12);
    inputLayout->setSpacing(8);

    // Control row: Modes + Web Search + Manual Browser / Context / Attach (compact icons + tooltips)
    auto* controlRow = new QHBoxLayout();
    controlRow->setSpacing(6);
    modeChatRadio_ = new QRadioButton("Chat", inputContainer);
    modeChatRadio_->setToolTip("Standard chat mode");
    modeCodeRadio_ = new QRadioButton("Code", inputContainer);
    modeCodeRadio_->setToolTip("Code mode (-c): output code only");
    modeShellRadio_ = new QRadioButton("Shell", inputContainer);
    modeShellRadio_->setToolTip("Shell mode (-s): generate & confirm shell command");
    modeChatRadio_->setChecked(true);

    controlRow->addWidget(modeChatRadio_);
    controlRow->addWidget(modeCodeRadio_);
    controlRow->addWidget(modeShellRadio_);

    controlRow->addSpacing(8);

    webSearchCheckBox_ = new QCheckBox(inputContainer);
    const QIcon globeOff = makeVectorIcon(UiIconKind::Globe, QColor("#d4d4d8"), 24);
    const QIcon globeOn = makeVectorIcon(UiIconKind::Globe, QColor("#10a37f"), 24);
    webSearchCheckBox_->setIcon(globeOff);
    webSearchCheckBox_->setIconSize(QSize(20, 20));
    webSearchCheckBox_->setAccessibleName("Web Search");
    webSearchCheckBox_->setToolTip("Enable Web Search RAG (fetch live JSON results, rank with BM25, cite [1], [2])");
    connect(webSearchCheckBox_, &QCheckBox::toggled, this, [this, globeOff, globeOn](bool checked) {
        if (webSearchCheckBox_) {
            webSearchCheckBox_->setIcon(checked ? globeOn : globeOff);
        }
    });
    controlRow->addWidget(webSearchCheckBox_);

    webSourceCombo_ = new QComboBox(inputContainer);
    webSourceCombo_->setAccessibleName("Web Search Source");
    webSourceCombo_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    webSourceCombo_->addItem("Auto (All Free)", "auto");
    webSourceCombo_->addItem("DuckDuckGo (Instant)", "duckduckgo");
    webSourceCombo_->addItem("Wikipedia", "wikipedia");
    webSourceCombo_->addItem("Stack Overflow", "stackoverflow");
    webSourceCombo_->addItem("Tavily (Web)", "tavily");
    webSourceCombo_->addItem("SearXNG (Local)", "searxng");
    webSourceCombo_->setToolTip(
        "Auto uses TAVILY_API_KEY / SEARXNG_URL if set, otherwise runs DuckDuckGo + Wikipedia + Stack Overflow in parallel.");
    const int srcIdx = webSourceCombo_->findData(QString::fromStdString(config_.web_search_provider));
    webSourceCombo_->setCurrentIndex(srcIdx >= 0 ? srcIdx : 0);
    fitComboBoxWidth(webSourceCombo_, config_.font_size, 165, 260);
    connect(webSourceCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!webSourceCombo_) return;
        config_.web_search_provider = webSourceCombo_->currentData().toString().toStdString();
        (void)config_.save();
        webSourceCombo_->setToolTip("Web Search source: " + webSourceCombo_->currentText());
        if (webSearchCheckBox_ && !webSearchCheckBox_->isChecked()) {
            statusBar()->showMessage(
                "Web search source set to " + webSourceCombo_->currentText() + " (check 🌐 to enable)",
                3500);
        }
    });
    controlRow->addWidget(webSourceCombo_);

    browserBtn_ = new QPushButton(inputContainer);
    browserBtn_->setIcon(makeVectorIcon(UiIconKind::ExternalLink, QColor("#d4d4d8"), 24));
    browserBtn_->setIconSize(QSize(20, 20));
    browserBtn_->setObjectName("compactIconBtn");
    browserBtn_->setFixedSize(34, 34);
    browserBtn_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    browserBtn_->setAccessibleName("Open in Browser");
    browserBtn_->setToolTip("Open prompt in default browser (0 MB extra RAM)");
    connect(browserBtn_, &QPushButton::clicked, this, &MainWindow::onOpenInBrowserClicked);
    controlRow->addWidget(browserBtn_);

    pasteCtxBtn_ = new QPushButton(inputContainer);
    pasteCtxBtn_->setIcon(makeVectorIcon(UiIconKind::Clipboard, QColor("#d4d4d8"), 24));
    pasteCtxBtn_->setIconSize(QSize(20, 20));
    pasteCtxBtn_->setObjectName("compactIconBtn");
    pasteCtxBtn_->setFixedSize(34, 34);
    pasteCtxBtn_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    pasteCtxBtn_->setAccessibleName("Paste Context");
    pasteCtxBtn_->setToolTip("Paste copied search text or URL from clipboard for BM25 RAG");
    connect(pasteCtxBtn_, &QPushButton::clicked, this, &MainWindow::onPasteContextClicked);
    controlRow->addWidget(pasteCtxBtn_);

    attachBtn_ = new QPushButton(inputContainer);
    attachBtn_->setIcon(makeVectorIcon(UiIconKind::Paperclip, QColor("#d4d4d8"), 24));
    attachBtn_->setIconSize(QSize(20, 20));
    attachBtn_->setObjectName("compactIconBtn");
    attachBtn_->setFixedSize(34, 34);
    attachBtn_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    attachBtn_->setAccessibleName("Attach File");
    attachBtn_->setToolTip("Attach file content as context");
    connect(attachBtn_, &QPushButton::clicked, this, &MainWindow::onAttachFileClicked);
    controlRow->addWidget(attachBtn_);

    quickTasksBtn_ = new QPushButton(inputContainer);
    quickTasksBtn_->setIcon(makeVectorIcon(UiIconKind::Bolt, QColor("#10a37f"), 24));
    quickTasksBtn_->setIconSize(QSize(20, 20));
    quickTasksBtn_->setObjectName("compactIconBtn");
    quickTasksBtn_->setFixedSize(34, 34);
    quickTasksBtn_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    quickTasksBtn_->setAccessibleName("Quick Local Tasks");
    quickTasksBtn_->setToolTip("Quick local tasks (offline, read-only, 0 API tokens)");
    connect(quickTasksBtn_, &QPushButton::clicked, this, [this]() {
        onQuickTasksMenuRequested(quickTasksBtn_);
    });
    controlRow->addWidget(quickTasksBtn_);

    expandPromptBtn_ = new QPushButton(inputContainer);
    expandPromptBtn_->setIcon(makeVectorIcon(UiIconKind::ExpandVert, QColor("#d4d4d8"), 24));
    expandPromptBtn_->setIconSize(QSize(20, 20));
    expandPromptBtn_->setObjectName("compactIconBtn");
    expandPromptBtn_->setFixedSize(34, 34);
    expandPromptBtn_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    expandPromptBtn_->setAccessibleName("Expand Prompt Input");
    expandPromptBtn_->setToolTip("Expand prompt input height (or drag grip bar above)");
    connect(expandPromptBtn_, &QPushButton::clicked, this, &MainWindow::togglePromptExpanded);
    controlRow->addWidget(expandPromptBtn_);

    attachmentLabel_ = new QLabel("", inputContainer);
    attachmentLabel_->setObjectName("attachmentLabel");
    attachmentLabel_->setVisible(false);
    controlRow->addWidget(attachmentLabel_);

    removeAttachmentBtn_ = new QPushButton("✕", inputContainer);
    removeAttachmentBtn_->setObjectName("iconBtn");
    removeAttachmentBtn_->setFixedWidth(24);
    removeAttachmentBtn_->setVisible(false);
    connect(removeAttachmentBtn_, &QPushButton::clicked, this, &MainWindow::onRemoveAttachmentClicked);
    controlRow->addWidget(removeAttachmentBtn_);

    controlRow->addStretch();
    inputLayout->addLayout(controlRow);

    // Drag-to-resize grip bar above the prompt input box
    promptResizeHandle_ = new PromptResizeHandle(inputContainer);
    connect(promptResizeHandle_, &PromptResizeHandle::draggedBy, this, [this](int deltaY) {
        if (!promptInput_) return;
        // Dragging UP (negative deltaY) increases height
        setPromptInputHeight(promptInput_->height() - deltaY);
    });
    connect(promptResizeHandle_, &PromptResizeHandle::toggleExpandRequested, this, &MainWindow::togglePromptExpanded);
    inputLayout->addWidget(promptResizeHandle_);

    // Input Edit + Buttons
    auto* promptRow = new QHBoxLayout();
    promptRow->setSpacing(10);

    promptInput_ = new PromptInputEdit(inputContainer);
    connect(promptInput_, &PromptInputEdit::sendRequested, this, &MainWindow::onSendClicked);
    promptRow->addWidget(promptInput_, 1);

    auto* btnCol = new QVBoxLayout();
    sendBtn_ = new QPushButton("Send", inputContainer);
    sendBtn_->setObjectName("sendBtn");
    sendBtn_->setFixedHeight(36);
    connect(sendBtn_, &QPushButton::clicked, this, &MainWindow::onSendClicked);
    btnCol->addWidget(sendBtn_);

    stopBtn_ = new QPushButton("Stop", inputContainer);
    stopBtn_->setObjectName("stopBtn");
    stopBtn_->setFixedHeight(36);
    stopBtn_->setVisible(false);
    connect(stopBtn_, &QPushButton::clicked, this, &MainWindow::onStopClicked);
    btnCol->addWidget(stopBtn_);

    promptRow->addLayout(btnCol);
    inputLayout->addLayout(promptRow);

    chatLayout->addWidget(inputContainer);
    splitter->addWidget(chatContainer);

    splitter->setCollapsible(0, false);
    splitter->setCollapsible(1, false);
    splitter->setSizes({260, 940});
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    rootLayout->addWidget(splitter, 1);

    statusBar()->showMessage(QString("ULWAI Assistant v") + QString::fromUtf8(ulwai::getVersion().data(), static_cast<int>(ulwai::getVersion().size())) + " Ready. (~40–90 MB RAM typical)");
}

AssistantMode MainWindow::getSelectedMode() const noexcept {
    if (modeCodeRadio_->isChecked()) return AssistantMode::Code;
    if (modeShellRadio_->isChecked()) return AssistantMode::Shell;
    return AssistantMode::Chat;
}

void MainWindow::setPromptInputHeight(int desiredHeight) {
    if (!promptInput_) return;
    const int baseH = std::clamp(scalePx(70, config_.font_size), 56, 120);
    const int minH = std::max(52, baseH - 14);
    const int maxH = std::max(minH + 80, std::min(460, height() / 2));
    const int clamped = std::clamp(desiredHeight, minH, maxH);
    promptInputCustomHeight_ = clamped;
    promptInputExpanded_ = (clamped > baseH + 36);
    promptInput_->setFixedHeight(clamped);
    promptInput_->updateGeometry();
    if (expandPromptBtn_) {
        expandPromptBtn_->setIcon(makeVectorIcon(
            promptInputExpanded_ ? UiIconKind::CollapseVert : UiIconKind::ExpandVert,
            promptInputExpanded_ ? QColor("#10a37f") : QColor("#d4d4d8"), 24));
        expandPromptBtn_->setToolTip(promptInputExpanded_
            ? "Collapse prompt input to compact height (or drag grip bar)"
            : "Expand prompt input height (or drag grip bar above)");
    }
}

void MainWindow::togglePromptExpanded() {
    if (!promptInput_) return;
    const int baseH = std::clamp(scalePx(70, config_.font_size), 56, 120);
    if (promptInputExpanded_) {
        promptInputCustomHeight_ = 0;
        promptInputExpanded_ = false;
        promptInput_->setFixedHeight(baseH);
        promptInput_->updateGeometry();
        if (expandPromptBtn_) {
            expandPromptBtn_->setIcon(makeVectorIcon(UiIconKind::ExpandVert, QColor("#d4d4d8"), 24));
            expandPromptBtn_->setToolTip("Expand prompt input height (or drag grip bar above)");
        }
    } else {
        const int docH = static_cast<int>(promptInput_->document()->size().height()) + 20;
        const int targetH = std::max(scalePx(210, config_.font_size), docH);
        setPromptInputHeight(targetH);
    }
}

void MainWindow::autoFitPromptForText() {
    if (!promptInput_) return;
    promptInput_->document()->setTextWidth(std::max(100, promptInput_->viewport()->width()));
    const int docH = static_cast<int>(promptInput_->document()->size().height()) + 22;
    const int baseH = std::clamp(scalePx(70, config_.font_size), 56, 120);
    if (docH > promptInput_->height()) {
        const int targetH = std::clamp(docH, baseH, std::max(baseH, scalePx(220, config_.font_size)));
        setPromptInputHeight(targetH);
    }
}

void MainWindow::selectPromptMode(local::PromptTargetMode mode) {
    if (mode == local::PromptTargetMode::Code && modeCodeRadio_) {
        modeCodeRadio_->setChecked(true);
    } else if (mode == local::PromptTargetMode::Shell && modeShellRadio_) {
        modeShellRadio_->setChecked(true);
    } else if (modeChatRadio_) {
        modeChatRadio_->setChecked(true);
    }
}

void MainWindow::updateQuickTasksBarVisibility() {
    if (!chatStack_) return;
    const bool isEmpty = conversation_.currentSession().messages.empty();
    chatStack_->setCurrentIndex(isEmpty ? 0 : 1);
}

void MainWindow::refreshActiveSessionView() {
    chatView_->renderSession(conversation_.currentSession());
    sidebar_->selectSession(conversation_.currentSession().id);
    updateQuickTasksBarVisibility();
}

void MainWindow::onQuickTasksMenuRequested(QWidget* anchor) {
    QMenu menu(this);
    menu.setStyleSheet(QString::fromStdString(getDialogDarkStylesheet(config_.font_size)));

    // 1. Offline Read-Only Tasks submenu
    QMenu* offlineMenu = menu.addMenu("Offline Read-Only Tasks");
    offlineMenu->setStyleSheet(menu.styleSheet());

    std::string_view lastCat;
    QMenu* currentSub = nullptr;
    for (const auto& spec : local::getPredefinedLocalTasks()) {
        if (spec.category != lastCat) {
            lastCat = spec.category;
            currentSub = offlineMenu->addMenu(QString::fromUtf8(spec.category.data(), static_cast<int>(spec.category.size())));
            currentSub->setStyleSheet(menu.styleSheet());
        }
        const QString title = QString::fromUtf8(spec.label.data(), static_cast<int>(spec.label.size()));
        const auto id = spec.id;
        QMenu* parentMenu = currentSub ? currentSub : offlineMenu;
        if (spec.pickerKind != local::PathPickerKind::None) {
            QMenu* pathSub = parentMenu->addMenu(title);
            pathSub->setStyleSheet(menu.styleSheet());
            QAction* typeAct = pathSub->addAction("Type Path in Prompt...");
            typeAct->setToolTip(QString::fromUtf8(spec.commandPreview.data(), static_cast<int>(spec.commandPreview.size())));
            connect(typeAct, &QAction::triggered, this, [this, id]() { onQuickTaskSelected(id); });

            const bool pickDir = (spec.pickerKind == local::PathPickerKind::Directory);
            QAction* browseAct = pathSub->addAction(pickDir ? "Browse Folder..." : "Browse File...");
            connect(browseAct, &QAction::triggered, this, [this, id, pickDir]() {
                const auto* sp = local::findLocalTaskSpec(id);
                if (!sp) return;
                const QString chosen = pickDir
                    ? QFileDialog::getExistingDirectory(this, "Choose Folder")
                    : QFileDialog::getOpenFileName(this, "Choose File", "", "All Files (*.*)");
                if (chosen.isEmpty()) return;
                const QString prefix = QString::fromUtf8(sp->promptPrefix.data(), static_cast<int>(sp->promptPrefix.size()));
                const QString query = QString("%1 \"%2\"").arg(prefix, chosen);
                submitPromptInternal(query, AssistantMode::Chat);
            });
        } else {
            QAction* act = parentMenu->addAction(title);
            act->setToolTip(QString::fromUtf8(spec.commandPreview.data(), static_cast<int>(spec.commandPreview.size())));
            connect(act, &QAction::triggered, this, [this, id]() { onQuickTaskSelected(id); });
        }
    }

    // 2. AI Shell Tasks submenu
    QMenu* shellRootMenu = menu.addMenu("AI Shell Tasks (Confirm First)");
    shellRootMenu->setStyleSheet(menu.styleSheet());

    std::string_view lastShellCat;
    QMenu* shellSub = nullptr;
    for (const auto& task : local::getAiShellTasks()) {
        if (task.category != lastShellCat) {
            lastShellCat = task.category;
            shellSub = shellRootMenu->addMenu(QString::fromUtf8(task.category.data(), static_cast<int>(task.category.size())));
            shellSub->setStyleSheet(menu.styleSheet());
        }
        const QString title = QString::fromUtf8(task.label.data(), static_cast<int>(task.label.size()));
        const QString tmpl = QString::fromUtf8(task.templatePrompt.data(), static_cast<int>(task.templatePrompt.size()));
        const QString hint = QString::fromUtf8(task.hint.data(), static_cast<int>(task.hint.size()));
        const bool needsInput = task.needsInput;
        QAction* act = (shellSub ? shellSub : shellRootMenu)->addAction(title);
        act->setToolTip(hint + " — always asks permission before running");
        connect(act, &QAction::triggered, this, [this, tmpl, needsInput]() {
            if (modeShellRadio_) modeShellRadio_->setChecked(true);
            if (needsInput) {
                if (promptInput_) {
                    promptInput_->setPlainText(tmpl);
                    promptInput_->setFocus();
                    QTextCursor cursor = promptInput_->textCursor();
                    cursor.movePosition(QTextCursor::End);
                    promptInput_->setTextCursor(cursor);
                }
                statusBar()->showMessage("Shell Mode selected — complete the prompt and press Enter (command will ask permission).", 4500);
            } else {
                submitPromptInternal(tmpl, AssistantMode::Shell);
            }
        });
    }

    // 3. AI Python Prompts submenu
    QMenu* pyRootMenu = menu.addMenu(QString("AI Python Prompts (%1, Stdlib Only)").arg(local::getAiPythonPrompts().size()));
    pyRootMenu->setStyleSheet(menu.styleSheet());

    std::string_view lastPyCat;
    QMenu* pySub = nullptr;
    for (const auto& py : local::getAiPythonPrompts()) {
        if (py.category != lastPyCat) {
            lastPyCat = py.category;
            pySub = pyRootMenu->addMenu(QString::fromUtf8(py.category.data(), static_cast<int>(py.category.size())));
            pySub->setStyleSheet(menu.styleSheet());
        }
        const QString title = QString::fromUtf8(py.label.data(), static_cast<int>(py.label.size()));
        const QString tmpl = QString::fromUtf8(py.templatePrompt.data(), static_cast<int>(py.templatePrompt.size()));
        const QString hint = QString::fromUtf8(py.hint.data(), static_cast<int>(py.hint.size()));
        QMenu* parentPy = pySub ? pySub : pyRootMenu;

        const auto targetMode = py.targetMode;
        const QString modeTag = (targetMode == local::PromptTargetMode::Code) ? "  [Code]" : "";
        const QString modeLabel = (targetMode == local::PromptTargetMode::Code) ? "Code Mode" : "Chat Mode";
        auto fillPythonPrompt = [this, targetMode, modeLabel](const QString& text) {
            selectPromptMode(targetMode);
            if (promptInput_) {
                promptInput_->setPlainText(text);
                autoFitPromptForText();
                promptInput_->setFocus();
                QTextCursor cursor = promptInput_->textCursor();
                cursor.movePosition(QTextCursor::End);
                promptInput_->setTextCursor(cursor);
            }
            statusBar()->showMessage(modeLabel + " selected — edit details if needed and press Enter to generate stdlib Python 3 output.", 4500);
        };

        if (py.pickerKind != local::PathPickerKind::None) {
            QMenu* pathSub = parentPy->addMenu(title + modeTag);
            pathSub->setStyleSheet(menu.styleSheet());
            QAction* typeAct = pathSub->addAction("Insert Prompt Template...");
            typeAct->setToolTip(hint + " — switches to " + modeLabel + " (stdlib-only Python 3)");
            connect(typeAct, &QAction::triggered, this, [fillPythonPrompt, tmpl]() { fillPythonPrompt(tmpl); });

            const bool pickDir = (py.pickerKind == local::PathPickerKind::Directory);
            const QString prefix = QString::fromUtf8(py.promptPrefix.data(), static_cast<int>(py.promptPrefix.size()));
            QAction* browseAct = pathSub->addAction(pickDir ? "Browse Folder..." : "Browse File...");
            connect(browseAct, &QAction::triggered, this, [this, fillPythonPrompt, prefix, pickDir]() {
                const QString chosen = pickDir
                    ? QFileDialog::getExistingDirectory(this, "Choose Folder")
                    : QFileDialog::getOpenFileName(this, "Choose File", "", "All Files (*.*)");
                if (chosen.isEmpty()) return;
                fillPythonPrompt(QString("%1 \"%2\"").arg(prefix, chosen));
            });
        } else {
            QAction* act = parentPy->addAction(title + modeTag);
            act->setToolTip(hint + " — switches to " + modeLabel + " (stdlib-only Python 3)");
            connect(act, &QAction::triggered, this, [fillPythonPrompt, tmpl]() { fillPythonPrompt(tmpl); });
        }
    }

    // 4. Ready-Made AI Prompts submenu
    QMenu* libRootMenu = menu.addMenu(QString("Ready-Made AI Prompts (%1)").arg(local::getReadyMadeAiPrompts().size()));
    libRootMenu->setStyleSheet(menu.styleSheet());

    std::string_view lastLibCat;
    QMenu* libSub = nullptr;
    for (const auto& rp : local::getReadyMadeAiPrompts()) {
        if (rp.category != lastLibCat) {
            lastLibCat = rp.category;
            libSub = libRootMenu->addMenu(QString::fromUtf8(rp.category.data(), static_cast<int>(rp.category.size())));
            libSub->setStyleSheet(menu.styleSheet());
        }
        const auto targetMode = rp.targetMode;
        const QString modeTag = (targetMode == local::PromptTargetMode::Code)
            ? "  [Code]" : (targetMode == local::PromptTargetMode::Shell ? "  [Shell]" : "");
        const QString modeName = (targetMode == local::PromptTargetMode::Code)
            ? "Code Mode" : (targetMode == local::PromptTargetMode::Shell ? "Shell Mode" : "Chat Mode");
        const QString title = QString::fromUtf8(rp.label.data(), static_cast<int>(rp.label.size())) + modeTag;
        const QString tmpl = QString::fromUtf8(rp.templatePrompt.data(), static_cast<int>(rp.templatePrompt.size()));
        const QString hint = QString::fromUtf8(rp.hint.data(), static_cast<int>(rp.hint.size()));
        QAction* act = (libSub ? libSub : libRootMenu)->addAction(title);
        act->setToolTip(hint + " — switches to " + modeName);
        connect(act, &QAction::triggered, this, [this, tmpl, targetMode, modeName]() {
            selectPromptMode(targetMode);
            if (promptInput_) {
                promptInput_->setPlainText(tmpl);
                autoFitPromptForText();
                promptInput_->setFocus();
                QTextCursor cursor = promptInput_->textCursor();
                cursor.movePosition(QTextCursor::End);
                promptInput_->setTextCursor(cursor);
            }
            statusBar()->showMessage("Prompt inserted in " + modeName + " — add your details/text and press Enter.", 4500);
        });
    }

    if (anchor) {
        menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height() + 4)));
    } else {
        menu.exec(QCursor::pos());
    }
}

void MainWindow::onQuickTaskSelected(local::LocalTaskId taskId) {
    const auto* spec = local::findLocalTaskSpec(taskId);
    if (!spec) return;
    const QString sample = QString::fromUtf8(spec->samplePrompt.data(), static_cast<int>(spec->samplePrompt.size()));
    if (spec->needsInput) {
        if (promptInput_) {
            promptInput_->setPlainText(sample);
            promptInput_->setFocus();
            QTextCursor cursor = promptInput_->textCursor();
            cursor.movePosition(QTextCursor::End);
            promptInput_->setTextCursor(cursor);
        }
        statusBar()->showMessage("Edit the input and press Enter to run locally.", 3500);
        return;
    }
    submitPromptInternal(sample, AssistantMode::Chat);
}

void MainWindow::onSendClicked() {
    if (isGenerating_) return;

    QString promptText = promptInput_->toPlainText().trimmed();
    if (promptText.isEmpty() && attachedFileContent_.empty() && attachedManualContext_.empty()) return;

    std::string fullPrompt = promptText.toStdString();
    QString rawQuery = promptText;
    const bool hadFile = !attachedFileContent_.empty();
    if (hadFile) {
        std::string fname = std::filesystem::path(attachedFilePath_).filename().string();
        fullPrompt = "[File: " + fname + "]\n" + attachedFileContent_ + "\n\nQuery: " + fullPrompt;
    }

    promptInput_->clear();
    submitPromptInternal(QString::fromStdString(fullPrompt), getSelectedMode(), rawQuery);
    if (hadFile || !attachedManualContext_.empty()) {
        onRemoveAttachmentClicked();
    }
}

void MainWindow::submitPromptInternal(const QString& promptText, AssistantMode mode, const QString& webQueryOverride) {
    if (isGenerating_) return;

    std::string fullPrompt = promptText.toStdString();
    std::string sys = config_.system_prompt;

    const auto localPolicy = local::parseLocalQueryPolicy(config_.local_query_policy);
    if (mode == AssistantMode::Chat && localPolicy != local::LocalQueryPolicy::Off) {
        const std::string matchText = webQueryOverride.trimmed().isEmpty()
            ? fullPrompt : webQueryOverride.trimmed().toStdString();
        auto localMatch = local::matchLocalQuery(matchText, false);
        if (localMatch.kind != local::MatchKind::None) {
            bool approved = (localPolicy == local::LocalQueryPolicy::Auto);
            if (!approved) {
                QMessageBox dlg(this);
                dlg.setWindowTitle("Local System Task — Permission Required");
                dlg.setIcon(QMessageBox::Question);
                dlg.setStyleSheet(QString::fromStdString(getDialogDarkStylesheet(config_.font_size)));
                dlg.setText(QString("<b>%1</b>").arg(QString::fromStdString(localMatch.label)));
                dlg.setInformativeText(
                    QString("This read-only local query can be answered offline without sending data to an AI API.\n\n"
                            "Will execute:\n  %1\n\n"
                            "You can change this default in Settings → Parameters.")
                        .arg(QString::fromStdString(localMatch.commandPreview)));
                QPushButton* allowOnceBtn = dlg.addButton("Allow Once", QMessageBox::AcceptRole);
                QPushButton* alwaysAllowBtn = dlg.addButton("Always Allow", QMessageBox::YesRole);
                QPushButton* forwardShellBtn = dlg.addButton("Forward to AI (Shell Mode)", QMessageBox::ActionRole);
                dlg.addButton("Cancel", QMessageBox::RejectRole);
                dlg.setDefaultButton(allowOnceBtn);
                dlg.exec();

                if (dlg.clickedButton() == allowOnceBtn) {
                    approved = true;
                } else if (dlg.clickedButton() == alwaysAllowBtn) {
                    approved = true;
                    config_.local_query_policy = "auto";
                    (void)config_.save();
                    statusBar()->showMessage("Local task policy set to Always Allow (change in Settings).", 4000);
                } else if (dlg.clickedButton() == forwardShellBtn) {
                    mode = AssistantMode::Shell;
                    if (modeShellRadio_) modeShellRadio_->setChecked(true);
                } else {
                    statusBar()->showMessage("Local task cancelled.", 2500);
                    return;
                }
            }
            if (approved) {
                auto localRes = local::executeLocalTask(localMatch);
                if (localMatch.kind == local::MatchKind::Exact) {
                    conversation_.addMessage(Role::User, fullPrompt, false);
                    chatView_->appendMessage(conversation_.currentSession().messages.back());
                    conversation_.addMessage(Role::Assistant, localRes.output, false, "", false, "local", localRes.commandPreview);
                    chatView_->appendMessage(conversation_.currentSession().messages.back());
                    sidebar_->refreshSessions();
                    sidebar_->selectSession(conversation_.currentSession().id);
                    updateQuickTasksBarVisibility();
                    updateMemoryUsageLabel();
                    statusBar()->showMessage(
                        QString("Answered locally (0 tokens): %1").arg(QString::fromStdString(localRes.commandPreview)),
                        4000);
                    return;
                }
                if (localRes.ok && !localRes.contextSnippet.empty()) {
                    if (!sys.empty()) sys += "\n\n";
                    sys += "[Live Local Context]\n" + localRes.contextSnippet + "\n[/Live Local Context]";
                }
            }
        }
    }

    bool isShell = (mode == AssistantMode::Shell);

    conversation_.addMessage(Role::User, fullPrompt, isShell);
    chatView_->appendMessage(conversation_.currentSession().messages.back());
    sidebar_->selectSession(conversation_.currentSession().id);
    updateQuickTasksBarVisibility();

    std::string engine = engineSelector_->currentData().toString().toStdString();
    auto client = ConversationManager::createClient(engine, config_);
    if (!client) {
        QMessageBox::critical(this, "Error", "Failed to create client for " + QString::fromStdString(engine));
        return;
    }

    if (mode == AssistantMode::Shell) {
        sys = "You are a shell command expert. User environment: " + platform::getSystemEnvironmentSummary() +
              ". Respond with ONLY the exact single-line raw shell command that works on this system. "
              "Prefer non-interactive flags when appropriate (e.g. `top -b -n 1` instead of bare `top` for quick snapshots, "
              "or avoid missing desktop-specific apps). No markdown fences, no explanations.";
    } else if (mode == AssistantMode::Code && sys.empty()) {
        sys = "You are an expert programmer. Provide ONLY the code formatted inside a markdown code block with the appropriate language identifier (e.g. ```python\n...\n```). Do not include conversational explanations or introductory text.";
    }

    isGenerating_ = true;
    activeRequestMode_ = mode;
    activeRequestEngine_ = engine;
    activeRequestModel_ = config_.resolveModel(engine);
    sendBtn_->setVisible(false);
    stopBtn_->setVisible(true);
    accumulatedStreamText_.clear();

    chatView_->startStreamingMessage();

    auto messages = conversation_.getContextMessages();
    const bool useWeb = webSearchCheckBox_ && webSearchCheckBox_->isChecked();
    const std::string webProvider = webSourceCombo_
        ? webSourceCombo_->currentData().toString().toStdString()
        : config_.web_search_provider;
    const bool appendSources = (mode != AssistantMode::Shell);
    std::string webQuery = webQueryOverride.trimmed().isEmpty() ? fullPrompt : webQueryOverride.trimmed().toStdString();
    std::string manualCtx = std::move(attachedManualContext_);
    attachedManualContext_.clear();
    std::string().swap(attachedManualContext_);
    currentWorker_ = new AiWorker(std::move(client), std::move(messages), sys, config_.stream_output,
                                  useWeb, webProvider,
                                  (useWeb || !manualCtx.empty()) ? std::move(webQuery) : std::string(),
                                  std::move(manualCtx), appendSources, this);
    connect(currentWorker_, &AiWorker::statusChanged, this, [this](const QString& status) {
        if (sender() == currentWorker_) statusBar()->showMessage(status, 5000);
    });
    connect(currentWorker_, &AiWorker::tokenReceived, this, &MainWindow::onTokenReceived);
    connect(currentWorker_, &AiWorker::finished, this, &MainWindow::onWorkerFinished);
    connect(currentWorker_, &QThread::finished, currentWorker_, &QObject::deleteLater);
    currentWorker_->start();
}

void MainWindow::onStopClicked() {
    if (activeShellProcess_) {
        stopActiveShellProcess();
        if (!isGenerating_) {
            sendBtn_->setVisible(true);
            stopBtn_->setVisible(false);
        }
    }
    if (currentWorker_) {
        disconnect(currentWorker_, &AiWorker::tokenReceived, this, &MainWindow::onTokenReceived);
        disconnect(currentWorker_, &AiWorker::finished, this, &MainWindow::onWorkerFinished);
        currentWorker_->cancel();
        currentWorker_ = nullptr;
    }
    if (!isGenerating_) return;
    isGenerating_ = false;
    sendBtn_->setVisible(true);
    stopBtn_->setVisible(false);

    if (!accumulatedStreamText_.empty()) {
        bool isShell = (activeRequestMode_ == AssistantMode::Shell);
        bool isCode = (activeRequestMode_ == AssistantMode::Code);
        conversation_.addMessage(Role::Assistant, accumulatedStreamText_, isShell, "", isCode,
                                 activeRequestEngine_, activeRequestModel_);
        chatView_->appendMessage(conversation_.currentSession().messages.back());
    }
}

void MainWindow::onTokenReceived(const QString& token) {
    if (!sender() || sender() != currentWorker_) return;
    accumulatedStreamText_.append(token.toStdString());
    chatView_->appendStreamingToken(token);
}

void MainWindow::onWorkerFinished(const QString& fullText, const QString& error) {
    if (!sender() || sender() != currentWorker_) return;
    currentWorker_ = nullptr;
    isGenerating_ = false;
    sendBtn_->setVisible(true);
    stopBtn_->setVisible(false);

    std::string response = fullText.toStdString();
    if (!error.isEmpty()) {
        response = "Error: " + error.toStdString();
    }
    if (response.empty() && !accumulatedStreamText_.empty()) {
        response = accumulatedStreamText_;
    }

    bool isShell = (activeRequestMode_ == AssistantMode::Shell);
    bool isCode = (activeRequestMode_ == AssistantMode::Code);
    conversation_.addMessage(Role::Assistant, response, isShell, "", isCode,
                             activeRequestEngine_, activeRequestModel_);
    chatView_->appendMessage(conversation_.currentSession().messages.back());
    sidebar_->refreshSessions();
    sidebar_->selectSession(conversation_.currentSession().id);
    updateMemoryUsageLabel();
}

void MainWindow::onAttachFileClicked() {
    QString path = QFileDialog::getOpenFileName(this, "Attach File as Context", "", "All Files (*.*)");
    if (path.isEmpty()) return;

    bool readOk = false;
    std::string content = utils::readFileContents(path.toStdString(), utils::kDefaultMaxFileReadBytes, &readOk);
    if (!readOk) {
        QMessageBox::warning(this, "Attach File Failed",
                             "Could not read the selected file (unreadable or exceeds 16 MB limit).");
        return;
    }

    attachedManualContext_.clear();
    std::string().swap(attachedManualContext_);

    attachedFilePath_ = path.toStdString();
    attachedFileContent_ = std::move(content);

    QString fname = QFileInfo(path).fileName();
    attachmentLabel_->setText(QString("📄 %1 (%2 KB)").arg(fname).arg(attachedFileContent_.size() / 1024 + 1));
    attachmentLabel_->setVisible(true);
    removeAttachmentBtn_->setVisible(true);
}

void MainWindow::onRemoveAttachmentClicked() {
    attachedFilePath_.clear();
    attachedFileContent_.clear();
    std::string().swap(attachedFileContent_);
    attachedManualContext_.clear();
    std::string().swap(attachedManualContext_);
    attachmentLabel_->clear();
    attachmentLabel_->setVisible(false);
    removeAttachmentBtn_->setVisible(false);
}

void MainWindow::onOpenInBrowserClicked() {
    const QString query = promptInput_ ? promptInput_->toPlainText().trimmed() : QString();
    if (query.isEmpty()) {
        statusBar()->showMessage("Type a prompt first, then click ↗ Browser to search in your browser.", 3500);
        return;
    }
    const QString encoded = QString::fromUtf8(QUrl::toPercentEncoding(query));
    const QUrl searchUrl("https://duckduckgo.com/?q=" + encoded);
    if (QDesktopServices::openUrl(searchUrl)) {
        statusBar()->showMessage("Opened search in browser. Copy text or a URL, then click 📋 Context.", 5000);
    } else {
        statusBar()->showMessage("Failed to launch default browser.", 4000);
    }
}

void MainWindow::onPasteContextClicked() {
    const QClipboard* clipboard = QApplication::clipboard();
    if (!clipboard) return;
    QString text = clipboard->text().trimmed();
    if (text.isEmpty()) {
        statusBar()->showMessage("Clipboard is empty. Copy search text or a URL from your browser first.", 3500);
        return;
    }

    constexpr size_t kMaxManualBytes = 256ULL * 1024ULL;
    std::string utf8 = text.toStdString();
    bool truncated = false;
    if (utf8.size() > kMaxManualBytes) {
        utf8.resize(kMaxManualBytes);
        truncated = true;
    }

    attachedFilePath_.clear();
    attachedFileContent_.clear();
    std::string().swap(attachedFileContent_);
    attachedManualContext_ = std::move(utf8);

    if (rag::isSingleHttpUrl(attachedManualContext_)) {
        const QUrl parsed(QString::fromStdString(attachedManualContext_));
        const QString host = parsed.host().isEmpty() ? QString("URL") : parsed.host();
        attachmentLabel_->setText(QString("🔗 %1").arg(host));
        statusBar()->showMessage("URL attached for BM25 RAG. Ask your follow-up and press Send.", 4000);
    } else {
        const size_t kb = attachedManualContext_.size() / 1024 + 1;
        attachmentLabel_->setText(QString("📋 Context (%1 KB%2)").arg(kb).arg(truncated ? "+" : ""));
        statusBar()->showMessage(
            truncated ? "Clipboard context attached (capped at 256 KB)." : "Clipboard context attached for BM25 RAG.",
            4000);
    }
    attachmentLabel_->setVisible(true);
    removeAttachmentBtn_->setVisible(true);
}

void MainWindow::onEngineChanged(int /*index*/) {
    config_.default_engine = engineSelector_->currentData().toString().toStdString();

    modelSelector_->blockSignals(true);
    modelSelector_->clear();

    if (config_.default_engine == "pollinations") {
        modelSelector_->setEditable(false);
        for (const auto& [id, label] : PollinationsClient::getAvailableModels()) {
            modelSelector_->addItem(QString::fromStdString(label), QString::fromStdString(id));
        }
        int curIdx = modelSelector_->findData(QString::fromStdString(config_.pollinations.model));
        if (curIdx >= 0) modelSelector_->setCurrentIndex(curIdx);
        modelSelector_->setEnabled(true);
    } else if (config_.default_engine == "openai" ||
               config_.default_engine == "ollama" ||
               config_.default_engine == "openrouter" ||
               config_.default_engine == "gemini" ||
               config_.default_engine == "groq") {
        const std::string curModel = config_.resolveModel(config_.default_engine);
        modelSelector_->setEditable(true);
        modelSelector_->addItem(QString::fromStdString(curModel), QString::fromStdString(curModel));
        modelSelector_->setCurrentText(QString::fromStdString(curModel));
        modelSelector_->setEnabled(true);
    } else {
        modelSelector_->setEditable(false);
        modelSelector_->addItem(QString::fromStdString(config_.resolveModel(config_.default_engine)),
                                QString::fromStdString(config_.resolveModel(config_.default_engine)));
        modelSelector_->setEnabled(false);
    }
    fitComboBoxWidth(modelSelector_, config_.font_size, 200, 420);
    modelSelector_->setToolTip(modelSelector_->currentText());
    modelSelector_->blockSignals(false);
    if (topBarLayout_) {
        topBarLayout_->invalidate();
        topBarLayout_->activate();
    }

    if (sender() == engineSelector_) {
        (void)config_.save();
        statusBar()->showMessage("Engine switched to " + QString::fromStdString(config_.default_engine), 3000);
    }
}

void MainWindow::onModelChanged(int /*index*/) {
    if (modelSelector_->currentIndex() < 0) return;
    if (config_.default_engine == "pollinations") {
        config_.pollinations.model = modelSelector_->currentData().toString().toStdString();
        (void)config_.save();
        statusBar()->showMessage("Pollinations model set to: " + QString::fromStdString(config_.pollinations.model), 3000);
    } else if (config_.default_engine == "openai") {
        config_.openai.model = modelSelector_->currentText().trimmed().toStdString();
        (void)config_.save();
        statusBar()->showMessage("OpenAI model set to: " + QString::fromStdString(config_.openai.model), 3000);
    } else if (config_.default_engine == "ollama") {
        config_.ollama.model = modelSelector_->currentText().trimmed().toStdString();
        (void)config_.save();
        statusBar()->showMessage("Ollama model set to: " + QString::fromStdString(config_.ollama.model), 3000);
    } else if (config_.default_engine == "openrouter") {
        config_.openrouter.model = modelSelector_->currentText().trimmed().toStdString();
        (void)config_.save();
        statusBar()->showMessage("OpenRouter model set to: " + QString::fromStdString(config_.openrouter.model), 3000);
    } else if (config_.default_engine == "gemini") {
        config_.gemini.model = modelSelector_->currentText().trimmed().toStdString();
        (void)config_.save();
        statusBar()->showMessage("Gemini model set to: " + QString::fromStdString(config_.gemini.model), 3000);
    } else if (config_.default_engine == "groq") {
        config_.groq.model = modelSelector_->currentText().trimmed().toStdString();
        (void)config_.save();
        statusBar()->showMessage("Groq model set to: " + QString::fromStdString(config_.groq.model), 3000);
    }
}

void MainWindow::onSearchTriggered() {
    if (!sidebar_) return;

    TitleSearchOptions options;
    options.case_sensitive = searchCaseBtn_ && searchCaseBtn_->isChecked();
    options.match_whole_word = searchWholeWordBtn_ && searchWholeWordBtn_->isChecked();
    options.use_regex = searchRegexBtn_ && searchRegexBtn_->isChecked();

    QString query = searchInput_ ? searchInput_->text() : "";
    sidebar_->filterSessionsByTitle(query, options);

    if (query.trimmed().isEmpty()) {
        statusBar()->showMessage(QString("Showing all %1 chats").arg(sidebar_->totalSessionCount()), 2000);
    } else {
        int matched = sidebar_->visibleSessionCount();
        int total = sidebar_->totalSessionCount();
        statusBar()->showMessage(
            QString("Search '%1': %2 of %3 chats found")
                .arg(query)
                .arg(matched)
                .arg(total),
            3000);
    }
}

void MainWindow::onSessionSelected(const QString& sessionId) {
    if (isGenerating_ || activeShellProcess_) onStopClicked();
    (void)conversation_.loadSession(sessionId.toStdString());
    refreshActiveSessionView();
}

void MainWindow::onNewChatRequested() {
    if (isGenerating_ || activeShellProcess_) onStopClicked();
    conversation_.newSession();
    sidebar_->refreshSessions();
    refreshActiveSessionView();
}

void MainWindow::onSettingsRequested() {
    SettingsDialog dlg(config_, conversation_, this);
    if (dlg.exec() == QDialog::Accepted || dlg.sessionsChanged()) {
        int idx = engineSelector_->findData(QString::fromStdString(config_.default_engine));
        if (idx >= 0) engineSelector_->setCurrentIndex(idx);
        chatView_->setSortLatestFirst(config_.chat_sort_latest_first);
        applyZoom(config_.font_size, true);
        refreshActiveSessionView();
        sidebar_->refreshSessions();
        statusBar()->showMessage("Settings updated successfully", 3000);
    }
}

void MainWindow::onAboutRequested() {
    const int baseFont = config_.font_size;
    auto sp = [baseFont](int px) noexcept { return scalePx(px, baseFont); };

    QDialog aboutDialog(this);
    aboutDialog.setWindowTitle("About ULWAI AI Assistant");
    int targetW = sp(580);
    int targetH = sp(585);
    if (QScreen* scr = screen()) {
        QSize avail = scr->availableGeometry().size();
        targetW = std::min(targetW, avail.width() - 40);
        targetH = std::min(targetH, avail.height() - 40);
    }
    aboutDialog.setMinimumSize(std::min(sp(480), targetW), std::min(sp(480), targetH));
    aboutDialog.resize(targetW, targetH);
    aboutDialog.setStyleSheet(QString(
        "QDialog { background-color: #141417; color: #f4f4f5; font-family: system-ui, -apple-system, sans-serif; font-size: %1px; }"
        "a { color: #00ffb2; text-decoration: none; font-weight: 600; }"
        "a:hover { color: #38bdf8; text-decoration: underline; }").arg(baseFont));

    auto* layout = new QVBoxLayout(&aboutDialog);
    layout->setContentsMargins(sp(32), sp(24), sp(32), sp(22));
    layout->setSpacing(sp(12));

    // Top Brand Logo
    auto* logoLbl = new QLabel(&aboutDialog);
    logoLbl->setAlignment(Qt::AlignCenter);
    bool logoLoaded = false;
    if (!topBarLogoSource_.isNull()) {
        logoLbl->setPixmap(topBarLogoSource_.scaledToHeight(sp(52), Qt::SmoothTransformation));
        logoLoaded = true;
    }
    if (logoLoaded) {
        layout->addWidget(logoLbl);
    } else {
        auto* title = new QLabel("<b>ULWAI</b> <span style='color:#10a37f;'>AI ASSISTANT</span>", &aboutDialog);
        title->setAlignment(Qt::AlignCenter);
        title->setStyleSheet(QString("font-size: %1px; font-weight: bold; color: #ffffff;").arg(sp(24)));
        layout->addWidget(title);
    }

    QString ver = QString::fromUtf8(ulwai::getVersion().data(), static_cast<int>(ulwai::getVersion().size()));
    auto* verLabel = new QLabel(
        QString("<span style='color:#00ffb2; font-weight: bold; background: #064e3b; padding: %1px %2px; border-radius: %3px; font-size: %4px; border: 1px solid #10b981;'>v%5 &bull; Native C++20</span>")
            .arg(sp(4)).arg(sp(16)).arg(sp(12)).arg(baseFont).arg(ver),
        &aboutDialog);
    verLabel->setAlignment(Qt::AlignCenter);
    layout->addWidget(verLabel);

    auto* desc = new QLabel("Ultra-Lightweight C++ AI Assistant for Desktop & Terminal.<br>Native C++20 performance with ~40–90 MB typical desktop RAM usage.", &aboutDialog);
    desc->setAlignment(Qt::AlignCenter);
    desc->setWordWrap(true);
    desc->setStyleSheet(QString("color: #a1a1aa; font-size: %1px; line-height: 1.5;").arg(sp(14)));
    layout->addWidget(desc);

    layout->addSpacing(sp(4));

    // Details Grid Frame (Two-column aligned layout scaled proportionally)
    auto* infoFrame = new QFrame(&aboutDialog);
    infoFrame->setObjectName("aboutCard");
    infoFrame->setStyleSheet(QString(
        "QFrame#aboutCard { background-color: #1a1a22; border: 1px solid #2f2f3d; border-radius: %1px; }"
        "QFrame#aboutCard QLabel { border: none; background: transparent; padding: 0px; font-size: %2px; }")
            .arg(sp(10)).arg(sp(15)));
    auto* gridLayout = new QGridLayout(infoFrame);
    gridLayout->setContentsMargins(sp(22), sp(18), sp(22), sp(18));
    gridLayout->setHorizontalSpacing(sp(16));
    gridLayout->setVerticalSpacing(sp(12));

    auto addRow = [&](int row, const QString& key, const QString& valHtml, bool isLink = false) {
        auto* keyLbl = new QLabel(key, infoFrame);
        keyLbl->setStyleSheet(QString("font-size: %1px; font-weight: bold; color: #cbd5e1;").arg(sp(15)));
        keyLbl->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        gridLayout->addWidget(keyLbl, row, 0);

        auto* valLbl = new QLabel(valHtml, infoFrame);
        valLbl->setStyleSheet(QString("font-size: %1px; color: #f1f5f9;").arg(sp(15)));
        valLbl->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        if (isLink) {
            valLbl->setOpenExternalLinks(true);
            QPalette pal = valLbl->palette();
            pal.setColor(QPalette::Link, QColor("#00ffb2"));
            pal.setColor(QPalette::LinkVisited, QColor("#00ffb2"));
            valLbl->setPalette(pal);
        }
        gridLayout->addWidget(valLbl, row, 1);
    };

    addRow(0, "Author / Creator:", "<b>EG1 (Gautam Jangid)</b>");
    addRow(1, "Official Portal:", "<a href='https://eg1.in' style='color:#00ffb2; text-decoration:none; font-weight:600;'>https://eg1.in</a>", true);
    addRow(2, "GitHub Account:", "<a href='https://github.com/EG1DOTIN' style='color:#00ffb2; text-decoration:none; font-weight:600;'>https://github.com/EG1DOTIN</a>", true);
    addRow(3, "Source Code:", "<a href='https://github.com/EG1DOTIN/ulwai' style='color:#00ffb2; text-decoration:none; font-weight:600;'>https://github.com/EG1DOTIN/ulwai</a>", true);
    addRow(4, "License:", "<span style='color:#38bdf8; font-weight:500;'>MIT License</span> (100% Free & Open Source)");

    layout->addWidget(infoFrame);

    // Update Checker Frame
    auto* updateFrame = new QFrame(&aboutDialog);
    updateFrame->setObjectName("updateCard");
    updateFrame->setStyleSheet(QString(
        "QFrame#updateCard { background-color: #1a1a22; border: 1px solid #2f2f3d; border-radius: %1px; }")
            .arg(sp(10)));
    auto* updateLayout = new QHBoxLayout(updateFrame);
    updateLayout->setContentsMargins(sp(18), sp(12), sp(18), sp(12));
    updateLayout->setSpacing(sp(14));

    auto* checkUpdatesBtn = new QPushButton("Check for Updates", updateFrame);
    checkUpdatesBtn->setObjectName("checkUpdatesBtn");
    checkUpdatesBtn->setCursor(Qt::PointingHandCursor);
    checkUpdatesBtn->setStyleSheet(QString(
        "QPushButton { background-color: #272730; color: #f4f4f5; border: 1px solid #3f3f46; border-radius: %1px; padding: %2px %3px; font-weight: 600; font-size: %4px; }"
        "QPushButton:hover { background-color: #32323e; border-color: #10b981; color: #ffffff; }"
        "QPushButton:disabled { background-color: #1c1c22; color: #71717a; border-color: #2e2e38; }")
            .arg(sp(6)).arg(sp(7)).arg(sp(16)).arg(baseFont));

    auto* updateStatusLbl = new QLabel("Click to verify latest release version online", updateFrame);
    updateStatusLbl->setStyleSheet(QString("color: #a1a1aa; font-size: %1px; border: none; background: transparent;").arg(baseFont));
    updateStatusLbl->setWordWrap(true);

    auto* downloadUpdateBtn = new QPushButton("Download Update", updateFrame);
    downloadUpdateBtn->setObjectName("downloadUpdateBtn");
    downloadUpdateBtn->setCursor(Qt::PointingHandCursor);
    downloadUpdateBtn->setVisible(false);
    downloadUpdateBtn->setStyleSheet(QString(
        "QPushButton { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #059669, stop:1 #10b981); color: #ffffff; border: none; border-radius: %1px; padding: %2px %3px; font-weight: bold; font-size: %4px; }"
        "QPushButton:hover { background: #10b981; }")
            .arg(sp(6)).arg(sp(7)).arg(sp(16)).arg(baseFont));

    updateLayout->addWidget(checkUpdatesBtn);
    updateLayout->addWidget(updateStatusLbl, 1);
    updateLayout->addWidget(downloadUpdateBtn);

    layout->addWidget(updateFrame);

    QPointer<QPushButton> checkBtnGuard(checkUpdatesBtn);
    QPointer<QLabel> statusLblGuard(updateStatusLbl);
    QPointer<QPushButton> downloadBtnGuard(downloadUpdateBtn);
    QPointer<UpdateCheckWorker> dialogUpdateWorker;

    connect(checkUpdatesBtn, &QPushButton::clicked, &aboutDialog, [&aboutDialog, &dialogUpdateWorker, checkBtnGuard, statusLblGuard, downloadBtnGuard]() {
        if (dialogUpdateWorker && dialogUpdateWorker->isRunning()) {
            return;
        }
        if (checkBtnGuard) {
            checkBtnGuard->setEnabled(false);
            checkBtnGuard->setText("Checking...");
        }
        if (statusLblGuard) {
            statusLblGuard->setText("<span style='color:#38bdf8;'>Querying GitHub for latest version...</span>");
        }
        if (downloadBtnGuard) {
            downloadBtnGuard->setVisible(false);
        }

        auto* worker = new UpdateCheckWorker(5, &aboutDialog);
        dialogUpdateWorker = worker;
        connect(worker, &UpdateCheckWorker::checkFinished, &aboutDialog,
                [checkBtnGuard, statusLblGuard, downloadBtnGuard](const ulwai::UpdateCheckResult& res) {
            if (checkBtnGuard) {
                checkBtnGuard->setEnabled(true);
                checkBtnGuard->setText("Check Again");
            }
            if (!statusLblGuard) return;

            if (res.success && res.update_available) {
                statusLblGuard->setText("<span style='color:#00ffb2; font-weight:bold;'>New version v" +
                    QString::fromStdString(res.latest_version) + " is available!</span>");
                if (downloadBtnGuard) {
                    downloadBtnGuard->setVisible(true);
                    QObject::disconnect(downloadBtnGuard.data(), nullptr, nullptr, nullptr);
                    QObject::connect(downloadBtnGuard.data(), &QPushButton::clicked, [url = res.release_url]() {
                        QDesktopServices::openUrl(QUrl(QString::fromStdString(url)));
                    });
                }
            } else if (res.success && !res.update_available) {
                statusLblGuard->setText("<span style='color:#10b981; font-weight: 500;'>✓ You have the latest version (v" +
                    QString::fromStdString(res.current_version) + ")</span>");
            } else {
                statusLblGuard->setText("<span style='color:#f87171;'>Check failed: " +
                    QString::fromStdString(res.error_message) + "</span>");
            }
        });
        connect(worker, &QThread::finished, worker, &QObject::deleteLater);
        worker->start();
    });

    layout->addStretch();

    auto* closeBtn = new QPushButton("Close", &aboutDialog);
    closeBtn->setCursor(Qt::PointingHandCursor);
    closeBtn->setStyleSheet(QString("QPushButton { background-color: #10a37f; color: #ffffff; border: none; border-radius: %1px; padding: %2px %3px; font-weight: bold; font-size: %4px; } QPushButton:hover { background-color: #0d8a6a; }")
                                .arg(sp(6)).arg(sp(9)).arg(sp(40)).arg(sp(14)));
    connect(closeBtn, &QPushButton::clicked, &aboutDialog, &QDialog::accept);

    auto* btnLayout = new QHBoxLayout();
    btnLayout->addStretch();
    btnLayout->addWidget(closeBtn);
    btnLayout->addStretch();
    layout->addLayout(btnLayout);

    aboutDialog.exec();
    if (dialogUpdateWorker) {
        disconnect(dialogUpdateWorker, nullptr, &aboutDialog, nullptr);
        dialogUpdateWorker->cancel();
        if (dialogUpdateWorker->isRunning()) {
            dialogUpdateWorker->wait(5000);
        }
    }
}

void MainWindow::checkUpdatesAsync(bool silentIfCurrent) {
    if (updateWorker_ && updateWorker_->isRunning()) {
        return;
    }
    updateWorker_ = new UpdateCheckWorker(4, this);
    connect(updateWorker_, &UpdateCheckWorker::checkFinished, this,
            [this, silentIfCurrent](const ulwai::UpdateCheckResult& res) {
        updateWorker_ = nullptr;
        if (res.success && res.update_available) {
            showUpdateNotification(res.latest_version, res.release_url);
        } else if (!silentIfCurrent && !res.success) {
            statusBar()->showMessage("Update check: " + QString::fromStdString(res.error_message), 5000);
        }
    });
    connect(updateWorker_, &QThread::finished, updateWorker_, &QObject::deleteLater);
    updateWorker_->start();
}

void MainWindow::showUpdateNotification(const std::string& latestVer, const std::string& releaseUrl) {
    if (!updateBannerBtn_ && topBarLayout_) {
        updateBannerBtn_ = new QPushButton(topBar_);
        updateBannerBtn_->setObjectName("updateBannerBtn");
        updateBannerBtn_->setCursor(Qt::PointingHandCursor);
        updateBannerBtn_->setFocusPolicy(Qt::NoFocus);
        updateBannerBtn_->setText("Update v" + QString::fromStdString(latestVer) + " Available");
        updateBannerBtn_->setToolTip("A new version of ULWAI AI Assistant is available! Click to download from GitHub.");

        connect(updateBannerBtn_, &QPushButton::clicked, [releaseUrl]() {
            QDesktopServices::openUrl(QUrl(QString::fromStdString(releaseUrl)));
        });

        if (aboutBtn_) {
            int aboutIndex = topBarLayout_->indexOf(aboutBtn_);
            if (aboutIndex >= 0) {
                topBarLayout_->insertWidget(aboutIndex, updateBannerBtn_);
                topBarLayout_->insertSpacing(aboutIndex + 1, 8);
            } else {
                topBarLayout_->addWidget(updateBannerBtn_);
            }
        } else {
            topBarLayout_->addWidget(updateBannerBtn_);
        }
    }

    statusBar()->showMessage("ULWAI update v" + QString::fromStdString(latestVer) + " is available! Click the update badge to download.", 10000);
}

void MainWindow::onExportRequested() {
    QString filter = "Markdown File (*.md);;HTML Document (*.html)";
    QString path = QFileDialog::getSaveFileName(this, "Export Conversation", "chat_export.md", filter);
    if (path.isEmpty()) return;

    std::string content;
    if (path.endsWith(".html", Qt::CaseInsensitive)) {
        content = conversation_.exportToHtml();
    } else {
        content = conversation_.exportToMarkdown();
    }

    std::ofstream out(path.toStdString());
    if (out.is_open()) {
        out << content;
        statusBar()->showMessage("Conversation exported to " + path, 4000);
    } else {
        QMessageBox::warning(this, "Export Failed", "Could not write to file: " + path);
    }
}

void MainWindow::flushShellOutputLive() {
    if (!shellOutputDirty_) return;
    shellOutputDirty_ = false;
    chatView_->updateMessageShellOutputLive(activeShellMessageIndex_, activeShellOutput_);
}

void MainWindow::stopActiveShellProcess() {
    if (!activeShellProcess_) return;
    if (shellFlushTimer_) shellFlushTimer_->stop();

    QProcess* proc = activeShellProcess_;
    activeShellProcess_ = nullptr;
    disconnect(proc, nullptr, this, nullptr);

    if (proc->state() != QProcess::NotRunning) {
        proc->terminate();
        if (!proc->waitForFinished(1500)) {
            proc->kill();
            proc->waitForFinished(1000);
        }
    }

    QByteArray tail = proc->readAllStandardOutput();
    if (!tail.isEmpty() && !activeShellTruncated_) {
        constexpr size_t kMaxShellOutputBytes = 256ULL * 1024ULL;
        const size_t remaining = kMaxShellOutputBytes - activeShellOutput_.size();
        const size_t toCopy = std::min(static_cast<size_t>(tail.size()), remaining);
        activeShellOutput_.append(tail.constData(), toCopy);
    }

    if (!activeShellOutput_.empty() && activeShellOutput_.back() != '\n') {
        activeShellOutput_.push_back('\n');
    }
    activeShellOutput_ += "[Cancelled by user]";
    (void)conversation_.updateMessageShellOutput(activeShellMessageIndex_, activeShellOutput_);
    chatView_->updateMessageShellOutputLive(activeShellMessageIndex_, activeShellOutput_);
    statusBar()->showMessage("Shell command cancelled.", 3000);
    proc->deleteLater();
}

void MainWindow::onShellOpenInTerminalRequested(size_t messageIndex, const QString& command) {
    if (platform::openCommandInTerminal(command.toStdString())) {
        const std::string msg = "[Opened in system terminal]";
        (void)conversation_.updateMessageShellOutput(messageIndex, msg);
        chatView_->updateMessageShellOutputLive(messageIndex, msg);
        statusBar()->showMessage("Opened command in system terminal.", 3000);
    } else {
        const std::string err = "Could not locate a system terminal emulator. Use [Copy Command] and run it manually.";
        (void)conversation_.updateMessageShellOutput(messageIndex, err);
        chatView_->updateMessageShellOutputLive(messageIndex, err);
        statusBar()->showMessage("No terminal emulator found.", 4000);
    }
}

void MainWindow::onShellFixWithAiRequested(size_t /*messageIndex*/, const QString& command, const QString& output) {
    if (isGenerating_) return;
    QString errSnippet = output.trimmed();
    if (errSnippet.size() > 1500) {
        errSnippet = errSnippet.left(1500) + "...";
    }
    QString fixPrompt = QString("The command `%1` failed on my system (%2) with output:\n%3\nSuggest a working single-line command for my system.")
                            .arg(command)
                            .arg(QString::fromStdString(platform::getSystemEnvironmentSummary()))
                            .arg(errSnippet);
    if (modeShellRadio_) {
        modeShellRadio_->setChecked(true);
    }
    submitPromptInternal(fixPrompt, AssistantMode::Shell);
}

void MainWindow::onShellCommandConfirmed(size_t messageIndex, const QString& command) {
    if (activeShellProcess_) {
        QMessageBox::information(this, "Command Running", "A shell command is already running. Click Stop (or press Esc) to cancel it first.");
        return;
    }

    const auto riskInfo = utils::classifyShellCommandRisk(command.toStdString());
    if (riskInfo.risk == utils::ShellCommandRisk::HighRisk) {
        QMessageBox msgBox(this);
        msgBox.setWindowTitle("High-Risk Shell Command");
        msgBox.setIcon(QMessageBox::Warning);
        msgBox.setStyleSheet(QString::fromStdString(getDialogDarkStylesheet(config_.font_size)));
        msgBox.setText(QString("<b>Warning: Potentially destructive command</b><br><br><code>%1</code>").arg(command.toHtmlEscaped()));
        msgBox.setInformativeText(QString::fromStdString(riskInfo.reason) +
                                  "\n\nFor safety, high-risk commands never run inline inside ULWAI. Review carefully before opening in your system terminal.");
        QPushButton* termBtn = msgBox.addButton("Open in Terminal", QMessageBox::ActionRole);
        QPushButton* cancelBtn = msgBox.addButton("Cancel", QMessageBox::RejectRole);
        msgBox.setDefaultButton(cancelBtn);
        msgBox.exec();
        if (msgBox.clickedButton() == termBtn) {
            onShellOpenInTerminalRequested(messageIndex, command);
        }
        return;
    }

    if (riskInfo.risk == utils::ShellCommandRisk::ElevatedOrInteractive) {
        QMessageBox msgBox(this);
        msgBox.setWindowTitle("Terminal Required (Elevated / Interactive)");
        msgBox.setIcon(QMessageBox::Information);
        msgBox.setStyleSheet(QString::fromStdString(getDialogDarkStylesheet(config_.font_size)));
        msgBox.setText(QString("This command must run in your system terminal:\n\n%1").arg(command));
        msgBox.setInformativeText(QString::fromStdString(riskInfo.reason) +
                                  "\n\nPasswords and root/package-manager commands are opened in your OS terminal only (ULWAI never handles passwords).");
        QPushButton* termBtn = msgBox.addButton("Open in Terminal", QMessageBox::AcceptRole);
        msgBox.addButton("Cancel", QMessageBox::RejectRole);
        msgBox.setDefaultButton(termBtn);
        msgBox.exec();
        if (msgBox.clickedButton() == termBtn) {
            onShellOpenInTerminalRequested(messageIndex, command);
        }
        return;
    }

    activeShellMessageIndex_ = messageIndex;
    activeShellOutput_.clear();
    activeShellTruncated_ = false;
    shellOutputDirty_ = false;

    chatView_->updateMessageShellOutputLive(messageIndex, "[Running command...]\n");
    statusBar()->showMessage("Running shell command (press Stop / Esc to cancel)...");

    auto* proc = new QProcess(this);
    activeShellProcess_ = proc;
    proc->setProcessChannelMode(QProcess::MergedChannels);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("TERM", "dumb");
    proc->setProcessEnvironment(env);

    sendBtn_->setVisible(false);
    stopBtn_->setVisible(true);

    connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc]() {
        if (proc != activeShellProcess_) return;
        QByteArray chunk = proc->readAllStandardOutput();
        if (chunk.isEmpty() || activeShellTruncated_) return;

        constexpr size_t kMaxShellOutputBytes = 256ULL * 1024ULL;
        if (activeShellOutput_.size() + static_cast<size_t>(chunk.size()) > kMaxShellOutputBytes) {
            const size_t remaining = kMaxShellOutputBytes - activeShellOutput_.size();
            activeShellOutput_.append(chunk.constData(), remaining);
            activeShellOutput_ += "\n... [Output truncated at 256 KB to stay within memory budget]";
            activeShellTruncated_ = true;
        } else {
            activeShellOutput_.append(chunk.constData(), static_cast<size_t>(chunk.size()));
        }
        shellOutputDirty_ = true;
    });

    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, proc](int exitCode, QProcess::ExitStatus exitStatus) {
        if (proc != activeShellProcess_) return;
        if (shellFlushTimer_) shellFlushTimer_->stop();

        QByteArray tail = proc->readAllStandardOutput();
        if (!tail.isEmpty() && !activeShellTruncated_) {
            constexpr size_t kMaxShellOutputBytes = 256ULL * 1024ULL;
            const size_t remaining = kMaxShellOutputBytes - activeShellOutput_.size();
            const size_t toCopy = std::min(static_cast<size_t>(tail.size()), remaining);
            activeShellOutput_.append(tail.constData(), toCopy);
        }

        if (activeShellOutput_.empty()) {
            activeShellOutput_ = (exitCode == 0) ? "[Command completed with no output]" : "";
        }
        if (exitStatus == QProcess::CrashExit) {
            activeShellOutput_ += "\n[Process crashed]";
        } else if (exitCode != 0) {
            if (!activeShellOutput_.empty() && activeShellOutput_.back() != '\n') {
                activeShellOutput_.push_back('\n');
            }
            activeShellOutput_ += "[Exit code: " + std::to_string(exitCode) + "]";
            if (activeShellOutput_.find("a password is required") != std::string::npos ||
                activeShellOutput_.find("no tty present") != std::string::npos ||
                activeShellOutput_.find("failed tty get") != std::string::npos ||
                activeShellOutput_.find("TERM environment variable") != std::string::npos) {
                activeShellOutput_ += "\n[Tip: Click Open in Terminal to run this interactive command directly.]";
            }
        }

        const size_t msgIdx = activeShellMessageIndex_;
        activeShellProcess_ = nullptr;
        shellOutputDirty_ = false;
        if (!isGenerating_) {
            sendBtn_->setVisible(true);
            stopBtn_->setVisible(false);
        }

        (void)conversation_.updateMessageShellOutput(msgIdx, activeShellOutput_);
        chatView_->updateMessageShellOutputLive(msgIdx, activeShellOutput_);
        statusBar()->showMessage(QString("Command finished (exit code %1)").arg(exitCode), 4000);
        proc->deleteLater();
    });

    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError error) {
        if (proc != activeShellProcess_ || error != QProcess::FailedToStart) return;
        if (shellFlushTimer_) shellFlushTimer_->stop();
        const size_t msgIdx = activeShellMessageIndex_;
        activeShellProcess_ = nullptr;
        if (!isGenerating_) {
            sendBtn_->setVisible(true);
            stopBtn_->setVisible(false);
        }
        std::string errMsg = "Failed to start shell process: " + proc->errorString().toStdString();
        (void)conversation_.updateMessageShellOutput(msgIdx, errMsg);
        chatView_->updateMessageShellOutputLive(msgIdx, errMsg);
        statusBar()->showMessage("Failed to start shell command.", 4000);
        proc->deleteLater();
    });

    if (shellFlushTimer_) shellFlushTimer_->start();

#if defined(_WIN32)
    proc->start("cmd.exe", QStringList() << "/c" << command);
#else
    proc->start("/bin/sh", QStringList() << "-c" << command);
#endif
}

void MainWindow::updateMemoryUsageLabel() {
    long memMb = 0;
#if defined(__linux__)
    std::ifstream statm("/proc/self/statm");
    long size, resident, share, text, lib, data, dt;
    if (statm >> size >> resident >> share >> text >> lib >> data >> dt) {
        long pageSizeKb = sysconf(_SC_PAGE_SIZE) / 1024;
        memMb = (resident * pageSizeKb) / 1024;
    }
#elif defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        memMb = pmc.WorkingSetSize / (1024 * 1024);
    }
#elif defined(__APPLE__)
    struct mach_task_basic_info info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
        memMb = static_cast<long>(info.resident_size / (1024 * 1024));
    }
#endif

    if (memMb > 0) {
        memoryLabel_->setText(QString("RAM: %1 MB").arg(memMb));
        const char* newLevel = (memMb >= 100) ? "crit" : ((memMb >= 80) ? "warn" : "ok");
        if (memoryLabel_->property("level").toString() != QLatin1String(newLevel)) {
            memoryLabel_->setProperty("level", newLevel);
            memoryLabel_->style()->unpolish(memoryLabel_);
            memoryLabel_->style()->polish(memoryLabel_);
        }
    }
}

} // namespace ulwai::ui
