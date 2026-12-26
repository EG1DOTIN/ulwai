/**
 * @file ChatBubbleView.cpp
 * @brief High-Performance Rich-Text Chat Bubble Renderer & Code Card Interactor.
 *
 * PURPOSE & ARCHITECTURAL ROLE:
 *   Specialized `QTextBrowser` that renders multi-turn conversation messages as styled
 *   chat bubbles resembling modern ChatGPT / LibreChat desktop interfaces.
 *   Provides interactive code cards with syntax styling and one-click copy buttons.
 *
 * KEY RESPONSIBILITIES & FEATURES:
 *   1. Lightweight HTML/CSS Bubble Rendering:
 *      - User prompts are right-aligned / distinctively styled in dark violet cards.
 *      - Assistant responses are rendered with clean typography, markdown headers, and code fences.
 *   2. Code Card Interaction (`onAnchorClicked`):
 *      - Intercepts clicks on internal links formatted as `copy://<index>`.
 *      - Copies code blocks directly to clipboard via `QClipboard` and displays feedback tooltip.
 *      - Dispatches external web links (`http://`, `https://`) safely to the user's default browser.
 *   3. Real-Time Token Streaming (`appendStreamingToken`):
 *      - Minimizes DOM reflows during active AI generation by incrementally appending tokens
 *        directly to the active assistant bubble block.
 *   4. Interactive Font Scaling:
 *      - Supports `Ctrl + MouseWheel` zoom, dynamically scaling font sizes between 9pt and 32pt.
 */

#include "ulwai/ui/ChatBubbleView.hpp"
#include "ulwai/ui/UiStyles.hpp"
#include "ulwai/Utils.hpp"
#include "ulwai/Platform.hpp"

#if defined(__linux__)
#include <malloc.h>
#endif

#include <QScrollBar>
#include <QDesktopServices>
#include <QApplication>
#include <QClipboard>
#include <QToolTip>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QTimer>
#include <algorithm>

namespace ulwai::ui {

ChatBubbleView::ChatBubbleView(QWidget* parent)
    : QTextBrowser(parent)
{
    sortLatestFirst_ = false; // Chronological order like ChatGPT
    setObjectName("chatBrowser");
    setOpenLinks(false);
    setOpenExternalLinks(false);
    setFocusPolicy(Qt::ClickFocus);
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    document()->setUndoRedoEnabled(false);
    document()->setDefaultStyleSheet(QString::fromStdString(getChatDocumentCss(fontSize_)));
    connect(this, &QTextBrowser::anchorClicked, this, &ChatBubbleView::onAnchorClicked);
}

void ChatBubbleView::setFontSize(int size) {
    int clamped = std::clamp(size, 9, 32);
    if (fontSize_ == clamped) return;
    fontSize_ = clamped;
    document()->setDefaultStyleSheet(QString::fromStdString(getChatDocumentCss(fontSize_)));
    renderFromCache();
}

void ChatBubbleView::setSortLatestFirst(bool latestFirst) {
    if (sortLatestFirst_ == latestFirst) return;
    sortLatestFirst_ = latestFirst;
    renderFromCache();
}

void ChatBubbleView::zoomIn(int delta) {
    setFontSize(fontSize_ + delta);
}

void ChatBubbleView::zoomOut(int delta) {
    setFontSize(fontSize_ - delta);
}

void ChatBubbleView::resetZoom() {
    setFontSize(13);
}

void ChatBubbleView::wheelEvent(QWheelEvent* event) {
    if (event->modifiers() & Qt::ControlModifier) {
        event->ignore();
        return;
    }
    QTextBrowser::wheelEvent(event);
}

void ChatBubbleView::renderSession(const ChatSession& session) {
    activeSessionId_ = session.id;
    cachedMessages_ = session.messages;
    renderFromCache();
}

QString ChatBubbleView::formatMessageHtml(const ChatMessage& msg, size_t messageIndex) {
    QString html;
    size_t codeOffset = currentCodeBlocks_.size();
    if (msg.role == Role::User) {
        html.append("<div class='message-row user-row'>");
        html.append("<div class='avatar-label avatar-user'><span class='avatar-icon'>👤</span> You <span class='time-label'>" +
                    QString::fromStdString(utils::escapeHtml(msg.timestamp)) + "</span></div>");
        html.append("<div class='user-text'>" + QString::fromStdString(utils::markdownToHtml(msg.content, codeOffset, &currentCodeBlocks_)) + "</div>");
        html.append("</div>");
    } else if (msg.role == Role::Assistant) {
        html.append("<div class='message-row'>");
        html.append("<div class='assistant-bubble'>");
        std::string assistantLabel = utils::formatAssistantLabel(msg.engine, msg.model, activeSessionId_);
        html.append("<div class='avatar-label avatar-assistant'><span class='avatar-icon'>✦</span> " +
                    QString::fromStdString(utils::escapeHtml(assistantLabel)) +
                    " <span class='time-label'>" +
                    QString::fromStdString(utils::escapeHtml(msg.timestamp)) + "</span></div>");

        if (msg.is_shell_command) {
            std::string cmd = utils::stripShellMarkdown(msg.content);
            size_t cmdIdx = currentShellCommands_.size();
            currentShellCommands_.push_back({messageIndex, cmd, msg.shell_command_output});
            const bool isInteractive = utils::isInteractiveShellCommand(cmd);
            const bool hasFailure = !msg.shell_command_output.empty() &&
                ((msg.shell_command_output.find("[Exit code:") != std::string::npos &&
                  msg.shell_command_output.find("[Exit code: 0]") == std::string::npos) ||
                 msg.shell_command_output.find("not found") != std::string::npos ||
                 msg.shell_command_output.find("Failed to start") != std::string::npos ||
                 msg.shell_command_output.find("[Process crashed]") != std::string::npos);

            html.append("<table class='shell-box' width='100%' cellpadding='0' cellspacing='0'>");
            html.append("<tr><td class='shell-cell'>");
            html.append("<div class='shell-title'>⚡ Generated Shell Command");
            if (isInteractive) {
                html.append(" <span style='color: #fbbf24; font-weight: normal; font-size: 0.9em;'>(interactive / TTY recommended)</span>");
            }
            html.append("</div>");
            html.append("<div class='shell-cmd'>" + QString::fromStdString(utils::escapeHtml(cmd)) + "</div>");
            html.append("<div style='margin-top: 8px;'>");
            html.append("<a href='shell-exec://" + QString::number(cmdIdx) +
                        "' class='copy-btn-link' style='color: #10a37f;'>[▶ Execute]</a>");
            html.append("&nbsp;&nbsp;&nbsp;");
            html.append("<a href='shell-term://" + QString::number(cmdIdx) +
                        "' class='copy-btn-link' style='color: #f59e0b;'>[🖥 Open in Terminal]</a>");
            html.append("&nbsp;&nbsp;&nbsp;");
            html.append("<a href='shell-copy://" + QString::number(cmdIdx) +
                        "' class='copy-btn-link' style='color: #38bdf8;'>[📋 Copy Command]</a>");
            if (hasFailure) {
                html.append("&nbsp;&nbsp;&nbsp;");
                html.append("<a href='shell-fix://" + QString::number(cmdIdx) +
                            "' class='copy-btn-link' style='color: #f87171;'>[↻ Fix with AI]</a>");
            }
            html.append("</div>");

            if (!msg.shell_command_output.empty()) {
                html.append("<div class='shell-output'><pre>" +
                            QString::fromStdString(utils::escapeHtml(msg.shell_command_output)) +
                            "</pre></div>");
            }
            html.append("</td></tr></table>");
        } else {
            html.append("<div>" + QString::fromStdString(utils::markdownToHtml(msg.content, codeOffset, &currentCodeBlocks_, msg.is_code_only)) + "</div>");
        }

        html.append("</div></div>");
    }
    return html;
}

void ChatBubbleView::renderFromCache() {
    currentCodeBlocks_.clear();
    currentShellCommands_.clear();

    QString html;
    html.append("<html><head></head><body>");

    if (cachedMessages_.empty()) {
        html.append("<div style='text-align: center; margin-top: 80px; color: #71717a;'>");
        html.append("<h2 style='color: #d4d4d8;'>How can I help you today?</h2>");
        html.append("<p style='color: #a1a1aa;'>ULWAI is an ultra-lightweight native C++20 AI assistant (~40–90 MB typical RAM).</p>");
        html.append("<p style='font-size: " + QString::number(std::max(10, scalePx(11, fontSize_))) +
                    "px; color: #71717a; margin-top: 12px;'>Tip: Use Ctrl + Mouse Scroll to zoom in/out.</p>");
        html.append("</div>");
        html.append("</body></html>");
        setHtml(html);
        return;
    }

    if (sortLatestFirst_) {
        for (size_t i = cachedMessages_.size(); i > 0; --i) {
            html.append(formatMessageHtml(cachedMessages_[i - 1], i - 1));
        }
    } else {
        // Chronological order (oldest at top, latest at bottom, like ChatGPT)
        for (size_t i = 0; i < cachedMessages_.size(); ++i) {
            if (i + 1 == cachedMessages_.size()) {
                html.append("<a name='latest_msg'></a>");
            }
            html.append(formatMessageHtml(cachedMessages_[i], i));
        }
    }

    html.append("</body></html>");
    setHtml(html);

    if (sortLatestFirst_) {
        verticalScrollBar()->setValue(0);
    } else {
        if (!cachedMessages_.empty()) {
            verticalScrollBar()->setValue(verticalScrollBar()->maximum());
            QTimer::singleShot(0, this, [this]() {
                verticalScrollBar()->setValue(verticalScrollBar()->maximum());
            });
        }
    }
}

void ChatBubbleView::updateMessageShellOutputLive(size_t messageIndex, const std::string& output) {
    if (messageIndex >= cachedMessages_.size()) return;
    cachedMessages_[messageIndex].is_shell_command = true;
    cachedMessages_[messageIndex].shell_command_output = output;

    auto* sb = verticalScrollBar();
    const bool followScroll = sortLatestFirst_
        ? (sb->value() <= 40)
        : ((sb->maximum() - sb->value()) <= 40);
    const int savedScroll = sb->value();

    renderFromCache();

    if (followScroll) {
        sb->setValue(sortLatestFirst_ ? 0 : sb->maximum());
    } else {
        sb->setValue(std::min(savedScroll, sb->maximum()));
    }
}

void ChatBubbleView::appendMessage(const ChatMessage& msg) {
    if (cachedMessages_.empty() || isStreaming_) {
        cachedMessages_.push_back(msg);
        isStreaming_ = false;
        renderFromCache();
        return;
    }

    size_t msgIndex = cachedMessages_.size();
    cachedMessages_.push_back(msg);
    QString msgHtml = formatMessageHtml(msg, msgIndex);

    QTextCursor cursor = textCursor();
    if (sortLatestFirst_) {
        cursor.movePosition(QTextCursor::Start);
        cursor.insertHtml(msgHtml);
        verticalScrollBar()->setValue(0);
    } else {
        cursor.movePosition(QTextCursor::End);
        cursor.insertHtml(msgHtml);
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
        QTimer::singleShot(0, this, [this]() {
            verticalScrollBar()->setValue(verticalScrollBar()->maximum());
        });
    }
}

void ChatBubbleView::startStreamingMessage() {
    isStreaming_ = true;
    streamingBuffer_.clear();

    const QString headerHtml =
        "<div class='message-row'><div class='assistant-bubble'>"
        "<div class='avatar-label avatar-assistant'><span class='avatar-icon'>✦</span> ULWAI AI (generating...)</div>"
        "</div></div>";

    QTextCursor cursor(document());
    if (sortLatestFirst_) {
        cursor.movePosition(QTextCursor::Start);
        cursor.insertHtml(headerHtml);
        cursor.movePosition(QTextCursor::PreviousCharacter);
        streamCursor_ = cursor;
        streamCursor_.movePosition(QTextCursor::EndOfBlock);
        verticalScrollBar()->setValue(0);
    } else {
        cursor.movePosition(QTextCursor::End);
        cursor.insertHtml(headerHtml);
        cursor.movePosition(QTextCursor::End);
        streamCursor_ = cursor;
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    }
}

void ChatBubbleView::appendStreamingToken(const QString& token) {
    if (!isStreaming_) return;
    streamingBuffer_.append(token);

    // Only auto-scroll if the user is already near the bottom (or top in latest-first mode)
    auto* sb = verticalScrollBar();
    const bool followScroll = sortLatestFirst_
        ? (sb->value() <= 40)
        : ((sb->maximum() - sb->value()) <= 40);

    streamCursor_.insertText(token);

    if (followScroll) {
        sb->setValue(sortLatestFirst_ ? 0 : sb->maximum());
    }
}

void ChatBubbleView::finishStreaming(const std::string& fullContent) {
    isStreaming_ = false;
    (void)fullContent;
    renderFromCache();
}

void ChatBubbleView::onAnchorClicked(const QUrl& link) {
    // Preserve vertical scroll position strictly so clicking links or copy code cards never jumps or scrolls
    int scrollPos = verticalScrollBar()->value();
    clearFocus();

    if (textCursor().hasSelection()) {
        QTextCursor c = textCursor();
        c.clearSelection();
        setTextCursor(c);
        verticalScrollBar()->setValue(scrollPos);
    }

    QString scheme = link.scheme();
    if (scheme == "http" || scheme == "https") {
        QDesktopServices::openUrl(link);
    } else if (scheme == "shell-exec") {
        bool ok = false;
        size_t idx = utils::parseCopyBlockIndex(link.toString().toStdString(), ok);
        if (ok && idx < currentShellCommands_.size()) {
            const auto& ref = currentShellCommands_[idx];
            emit shellCommandConfirmed(ref.messageIndex, QString::fromStdString(ref.command));
        }
    } else if (scheme == "shell-term") {
        bool ok = false;
        size_t idx = utils::parseCopyBlockIndex(link.toString().toStdString(), ok);
        if (ok && idx < currentShellCommands_.size()) {
            const auto& ref = currentShellCommands_[idx];
            emit shellOpenInTerminalRequested(ref.messageIndex, QString::fromStdString(ref.command));
        }
    } else if (scheme == "shell-fix") {
        bool ok = false;
        size_t idx = utils::parseCopyBlockIndex(link.toString().toStdString(), ok);
        if (ok && idx < currentShellCommands_.size()) {
            const auto& ref = currentShellCommands_[idx];
            emit shellFixWithAiRequested(ref.messageIndex,
                                         QString::fromStdString(ref.command),
                                         QString::fromStdString(ref.output));
        }
    } else if (scheme == "shell-copy") {
        bool ok = false;
        size_t idx = utils::parseCopyBlockIndex(link.toString().toStdString(), ok);
        if (ok && idx < currentShellCommands_.size()) {
            QString cmd = QString::fromStdString(currentShellCommands_[idx].command);
            auto* cb = QApplication::clipboard();
            if (cb) {
                cb->setText(cmd, QClipboard::Clipboard);
            }
            QToolTip::showText(QCursor::pos(), "✔ Copied shell command to clipboard!", this, QRect(), 2000);
        }
    } else if (scheme == "copy" || scheme == "copy-code") {
        bool ok = false;
        size_t idx = utils::parseCopyBlockIndex(link.toString().toStdString(), ok);
        if (ok && idx < currentCodeBlocks_.size()) {
            QString code = QString::fromStdString(currentCodeBlocks_[idx].code);
            auto* cb = QApplication::clipboard();
            if (cb) {
                cb->setText(code, QClipboard::Clipboard);
            }
            QToolTip::showText(QCursor::pos(), "✔ Copied code to clipboard!", this, QRect(), 2500);
            emit codeCopied(code);
        }
    }

    verticalScrollBar()->setValue(scrollPos);
}

} // namespace ulwai::ui
