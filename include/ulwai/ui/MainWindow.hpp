/**
 * @file MainWindow.hpp
 * @brief Primary Desktop GUI Application Window & Asynchronous Worker Thread Interface.
 */

#pragma once

#include <QMainWindow>
#include <QTextEdit>
#include <QLineEdit>
#include <QPushButton>
#include <QComboBox>
#include <QLabel>
#include <QRadioButton>
#include <QCheckBox>
#include <QHBoxLayout>
#include <QStackedWidget>
#include <QThread>
#include <QProcess>
#include <atomic>
#include "ulwai/Config.hpp"
#include "ulwai/ConversationManager.hpp"
#include "ulwai/LocalQuerySolver.hpp"
#include "ulwai/ui/SessionSidebar.hpp"
#include "ulwai/ui/ChatBubbleView.hpp"

namespace ulwai::ui {

class PromptInputEdit : public QTextEdit {
    Q_OBJECT
public:
    explicit PromptInputEdit(QWidget* parent = nullptr);
signals:
    void sendRequested();
protected:
    void keyPressEvent(QKeyEvent* event) override;
};

class PromptResizeHandle : public QWidget {
    Q_OBJECT
public:
    explicit PromptResizeHandle(QWidget* parent = nullptr);
signals:
    void draggedBy(int deltaY);
    void toggleExpandRequested();
protected:
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
private:
    bool dragging_{false};
    bool hovered_{false};
    int lastGlobalY_{0};
};

class AiWorker : public QThread {
    Q_OBJECT
public:
    AiWorker(std::shared_ptr<IApiClient> client,
             std::vector<ChatMessage> messages,
             std::string systemPrompt,
             bool streamOutput = true,
             bool webSearch = false,
             std::string webProvider = "auto",
             std::string webQuery = "",
             std::string manualContext = "",
             bool appendSources = true,
             QObject* parent = nullptr);

    void cancel();

signals:
    void statusChanged(const QString& status);
    void tokenReceived(const QString& token);
    void finished(const QString& fullText, const QString& error);

protected:
    void run() override;

private:
    std::shared_ptr<IApiClient> client_;
    std::vector<ChatMessage> messages_;
    std::string systemPrompt_;
    bool streamOutput_{true};
    bool webSearch_{false};
    std::string webProvider_{"auto"};
    std::string webQuery_;
    std::string manualContext_;
    bool appendSources_{true};
    std::atomic<bool> cancelled_{false};
};

class UpdateCheckWorker : public QThread {
    Q_OBJECT
public:
    explicit UpdateCheckWorker(long timeoutSeconds, QObject* parent = nullptr);
    void cancel() noexcept { cancelled_.store(true, std::memory_order_relaxed); }
signals:
    void checkFinished(const ulwai::UpdateCheckResult& result);
protected:
    void run() override;
private:
    long timeoutSeconds_;
    std::atomic<bool> cancelled_{false};
};

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(Config& config, ConversationManager& conversation, QWidget* parent = nullptr);
    ~MainWindow() override;

    void showUpdateNotification(const std::string& latestVer, const std::string& releaseUrl);
    void checkUpdatesAsync(bool silentIfCurrent = true);

    void applyZoom(int newSize, bool refreshFullStyle = false);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void onSendClicked();
    void onStopClicked();
    void onAttachFileClicked();
    void onRemoveAttachmentClicked();
    void onQuickTasksMenuRequested(QWidget* anchor);
    void onQuickTaskSelected(local::LocalTaskId taskId);
    void onOpenInBrowserClicked();
    void onPasteContextClicked();
    void onEngineChanged(int index);
    void onModelChanged(int index);
    void onSessionSelected(const QString& sessionId);
    void onNewChatRequested();
    void onSettingsRequested();
    void onAboutRequested();
    void onExportRequested();
    void onShellCommandConfirmed(size_t messageIndex, const QString& command);
    void onShellOpenInTerminalRequested(size_t messageIndex, const QString& command);
    void onShellFixWithAiRequested(size_t messageIndex, const QString& command, const QString& output);

    void onTokenReceived(const QString& token);
    void onWorkerFinished(const QString& fullText, const QString& error);

    /**
     * @brief Triggered when the top bar search query or filter toggles change.
     */
    void onSearchTriggered();

    void updateMemoryUsageLabel();

private:
    Config& config_;
    ConversationManager& conversation_;

    SessionSidebar* sidebar_{nullptr};
    ChatBubbleView* chatView_{nullptr};
    PromptInputEdit* promptInput_{nullptr};
    PromptResizeHandle* promptResizeHandle_{nullptr};
    QPushButton* expandPromptBtn_{nullptr};
    QPushButton* sendBtn_{nullptr};
    QPushButton* stopBtn_{nullptr};
    QComboBox* engineSelector_{nullptr};
    QComboBox* modelSelector_{nullptr};
    QLineEdit* searchInput_{nullptr};
    QPushButton* searchBtn_{nullptr};
    QPushButton* searchCaseBtn_{nullptr};
    QPushButton* searchWholeWordBtn_{nullptr};
    QPushButton* searchRegexBtn_{nullptr};
    QLabel* memoryLabel_{nullptr};
    QLabel* topBarLogo_{nullptr};
    QPixmap topBarLogoSource_;
    QWidget* topBar_{nullptr};
    QHBoxLayout* topBarLayout_{nullptr};
    QPushButton* aboutBtn_{nullptr};
    QPushButton* refreshLayoutBtn_{nullptr};
    QPushButton* browserBtn_{nullptr};
    QPushButton* pasteCtxBtn_{nullptr};
    QPushButton* attachBtn_{nullptr};
    QPushButton* quickTasksBtn_{nullptr};
    QStackedWidget* chatStack_{nullptr};
    QWidget* emptyQuickTasksBar_{nullptr};
    QLabel* welcomeTitleLbl_{nullptr};
    QLabel* welcomeSubLbl_{nullptr};
    QLabel* welcomeTipLbl_{nullptr};
    QPushButton* emptyQuickTasksBtn_{nullptr};
    QPushButton* updateBannerBtn_{nullptr};
    QLabel* attachmentLabel_{nullptr};
    QPushButton* removeAttachmentBtn_{nullptr};

    QRadioButton* modeChatRadio_{nullptr};
    QRadioButton* modeCodeRadio_{nullptr};
    QRadioButton* modeShellRadio_{nullptr};
    QCheckBox* webSearchCheckBox_{nullptr};
    QComboBox* webSourceCombo_{nullptr};

    std::string attachedFilePath_;
    std::string attachedFileContent_;
    std::string attachedManualContext_;

    AiWorker* currentWorker_{nullptr};
    AssistantMode activeRequestMode_{AssistantMode::Chat};
    std::string activeRequestEngine_;
    std::string activeRequestModel_;
    std::string accumulatedStreamText_;
    bool isGenerating_{false};
    int zoomDeltaAccumulator_{0};
    UpdateCheckWorker* updateWorker_{nullptr};
    QTimer* zoomSaveTimer_{nullptr};
    QProcess* activeShellProcess_{nullptr};
    size_t activeShellMessageIndex_{0};
    std::string activeShellOutput_;
    bool activeShellTruncated_{false};
    QTimer* shellFlushTimer_{nullptr};
    bool shellOutputDirty_{false};
    int promptInputCustomHeight_{0};
    bool promptInputExpanded_{false};

    void stopActiveShellProcess();
    void flushShellOutputLive();
    void setPromptInputHeight(int desiredHeight);
    void togglePromptExpanded();
    void autoFitPromptForText();
    void selectPromptMode(local::PromptTargetMode mode);
    void submitPromptInternal(const QString& promptText, AssistantMode mode, const QString& webQueryOverride = QString());

    void setupUi();
    void refreshUiLayout();
    void refreshActiveSessionView();
    void updateQuickTasksBarVisibility();
    [[nodiscard]] AssistantMode getSelectedMode() const noexcept;
};

} // namespace ulwai::ui
