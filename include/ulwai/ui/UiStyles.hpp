/**
 * @file UiStyles.hpp
 * @brief Modern ChatGPT / LibreChat Inspired Dark Theme QSS & HTML/CSS Stylesheets.
 *
 * PURPOSE & ARCHITECTURAL ROLE:
 *   Centralized styling repository for ULWAI's desktop graphical user interface.
 *   Provides dynamic, DPI-aware Qt Style Sheets (QSS) for desktop widgets and HTML/CSS
 *   document styling for the chat message pane (`ChatBubbleView`).
 *
 * KEY FUNCTIONS:
 *   - `getDarkAppStylesheet(int baseFontSize)`: Comprehensive QSS for MainWindow, SessionSidebar,
 *     PromptInputEdit, and SettingsDialog.
 *   - `getChatDocumentCss(int baseFontSize)`: Web-standard CSS for Markdown bubbles, syntax-highlighted
 *     code cards, and copy buttons.
 */

#pragma once

#include <string>
#include <sstream>
#include <algorithm>
#include <cmath>

namespace ulwai::ui {

/**
 * @brief Scales a base pixel dimension (designed at 13px font) proportionally to baseFontSize.
 */
[[nodiscard]] inline int scalePx(int basePx, int baseFontSize = 13) noexcept {
    const int font = std::clamp(baseFontSize, 9, 32);
    return std::max(1, static_cast<int>(std::lround(static_cast<double>(basePx) * (static_cast<double>(font) / 13.0))));
}

inline std::string getDialogDarkStylesheet(int font) {
    std::ostringstream ss;
    ss << R"(
        QFileDialog, QMessageBox, QInputDialog {
            background-color: #1a1a20;
            color: #ececec;
            font-size: )" << font << R"(px;
        }
        QMenu {
            background-color: #202026;
            color: #f4f4f5;
            border: 1px solid #3f3f46;
            border-radius: 6px;
            padding: 4px;
            font-size: )" << font << R"(px;
        }
        QMenu::item {
            background-color: transparent;
            color: #f4f4f5;
            padding: 6px 20px 6px 12px;
            border-radius: 4px;
        }
        QMenu::item:selected {
            background-color: #0f766e;
            color: #ffffff;
        }
        QMenu::item:disabled {
            color: #6b7280;
            background-color: transparent;
        }
        QMenu::separator {
            height: 1px;
            background: #383842;
            margin: 4px 8px;
        }
        QInputDialog QLabel {
            color: #ececec;
            background: transparent;
        }
        QInputDialog QLineEdit {
            background-color: #141418;
            color: #ffffff;
            border: 1px solid #3f3f46;
            border-radius: 5px;
            padding: 6px 8px;
        }
        QInputDialog QLineEdit:focus {
            border-color: #10a37f;
        }
        QInputDialog QPushButton {
            background-color: #27272a;
            color: #f4f4f5;
            border: 1px solid #4b5563;
            border-radius: 5px;
            padding: 6px 14px;
        }
        QInputDialog QPushButton:hover {
            background-color: #3f3f46;
            border-color: #10a37f;
        }
        QFileDialog QWidget, QMessageBox QWidget {
            color: #ececec;
        }
        QFileDialog QLabel, QMessageBox QLabel {
            color: #ececec;
            background: transparent;
        }
        QFileDialog QTreeView, QFileDialog QListView, QFileDialog QTableView {
            background-color: #141418;
            color: #ececec;
            alternate-background-color: #1c1c22;
            border: 1px solid #383842;
            selection-background-color: #0f766e;
            selection-color: #ffffff;
            outline: none;
        }
        QFileDialog QTreeView::item:hover, QFileDialog QListView::item:hover {
            background-color: #27272a;
        }
        QFileDialog QHeaderView::section {
            background-color: #24242a;
            color: #d4d4d8;
            border: 1px solid #383842;
            padding: 4px 8px;
        }
        QFileDialog QLineEdit {
            background-color: #141418;
            color: #ffffff;
            border: 1px solid #3f3f46;
            border-radius: 5px;
            padding: 4px 8px;
        }
        QFileDialog QPushButton, QMessageBox QPushButton {
            background-color: #27272a;
            color: #f4f4f5;
            border: 1px solid #4b5563;
            border-radius: 5px;
            padding: 5px 12px;
        }
        QFileDialog QToolButton {
            background-color: #27272a;
            color: #f4f4f5;
            border: 1px solid #4b5563;
            border-radius: 5px;
            padding: 3px;
            min-width: 24px;
            min-height: 24px;
            icon-size: 16px;
        }
        QFileDialog QPushButton:hover, QFileDialog QToolButton:hover, QMessageBox QPushButton:hover {
            background-color: #3f3f46;
            border-color: #10a37f;
        }
        QFileDialog QPushButton:disabled, QMessageBox QPushButton:disabled {
            background-color: #1c1c20;
            color: #6b7280;
            border-color: #2e2e34;
        }
        QFileDialog QFrame {
            background-color: #1a1a20;
            border-color: #383842;
        }
        QFileDialog QSplitter::handle {
            background-color: #2e2e34;
        }
        QFileDialog QAbstractScrollArea::corner {
            background-color: #141418;
        }
        QFileDialog QScrollBar:vertical, QFileDialog QScrollBar:horizontal {
            background-color: #141418;
            border: none;
        }
        QFileDialog QScrollBar:vertical {
            width: 8px;
        }
        QFileDialog QScrollBar:horizontal {
            height: 8px;
        }
        QFileDialog QScrollBar::handle:vertical, QFileDialog QScrollBar::handle:horizontal {
            background-color: #3f3f46;
            border-radius: 4px;
            min-height: 24px;
            min-width: 24px;
        }
        QFileDialog QScrollBar::handle:vertical:hover, QFileDialog QScrollBar::handle:horizontal:hover {
            background-color: #52525b;
        }
        QFileDialog QScrollBar::add-line:vertical, QFileDialog QScrollBar::sub-line:vertical,
        QFileDialog QScrollBar::add-line:horizontal, QFileDialog QScrollBar::sub-line:horizontal {
            width: 0px;
            height: 0px;
            background: none;
            border: none;
        }
        QFileDialog QScrollBar::add-page:vertical, QFileDialog QScrollBar::sub-page:vertical,
        QFileDialog QScrollBar::add-page:horizontal, QFileDialog QScrollBar::sub-page:horizontal {
            background: none;
        }
        QToolTip {
            background-color: #202026;
            color: #f4f4f5;
            border: 1px solid #4b5563;
            border-radius: 6px;
            padding: 6px 10px;
            font-size: )" << std::clamp(font - 1, 11, 16) << R"(px;
            opacity: 245;
        }
    )";
    return ss.str();
}

inline std::string getDarkAppStylesheet(int baseFontSize = 13) {
    int font = std::clamp(baseFontSize, 9, 32);
    int inputFont = scalePx(14, font);
    int padV = scalePx(6, font);
    int padH = scalePx(11, font);
    int smallFont = std::max(8, scalePx(11, font));
    int badgeFont = std::max(8, scalePx(12, font));
    int logoFont = scalePx(18, font);
    int radiusSm = scalePx(6, font);
    int radiusMd = scalePx(8, font);
    int radiusLg = scalePx(12, font);
    std::ostringstream ss;
    ss << R"(
        QMainWindow {
            background-color: #171717;
            color: #ececec;
        }
        QWidget {
            font-family: "Noto Sans Devanagari", "Noto Sans", -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, "DejaVu Sans", "Liberation Sans", "Helvetica Neue", Arial, sans-serif;
            font-size: )" << font << R"(px;
            color: #ececec;
        }
        #topBar {
            background-color: #171717;
            border-bottom: 1px solid #303030;
            padding: )" << scalePx(4, font) << "px " << scalePx(12, font) << R"(px;
        }
        QLabel#topBarLogo {
            font-size: )" << logoFont << R"(px;
            font-weight: bold;
        }
        QLabel#memoryBadge {
            color: #10a37f;
            font-weight: bold;
            font-size: )" << badgeFont << R"(px;
            background: #222;
            border-radius: )" << scalePx(4, font) << R"(px;
            padding: )" << scalePx(2, font) << "px " << scalePx(8, font) << R"(px;
            border: 1px solid #10a37f;
        }
        QLabel#memoryBadge[level="warn"] {
            color: #f59e0b;
            border: 1px solid #f59e0b;
        }
        QLabel#memoryBadge[level="crit"] {
            color: #ef4444;
            border: 1px solid #ef4444;
        }
        QLabel#attachmentLabel {
            color: #38bdf8;
            font-weight: bold;
            font-size: )" << font << R"(px;
        }
        QPushButton#aboutTopBtn {
            background-color: #202024;
            color: #e4e4e7;
            border: 1px solid #3f3f46;
            border-radius: )" << radiusSm << R"(px;
            padding: 0px;
            font-size: )" << font << R"(px;
            font-weight: 500;
        }
        QPushButton#compactIconBtn {
            background-color: transparent;
            color: #b4b4b4;
            border: 1px solid #383838;
            border-radius: )" << radiusSm << R"(px;
            padding: 0px;
            font-size: )" << font << R"(px;
            outline: none;
        }
        QPushButton#compactIconBtn:hover {
            background-color: #262626;
            color: #ffffff;
            border: 1px solid #10a37f;
        }
        QPushButton#aboutTopBtn:hover {
            background-color: #2d2d34;
            color: #ffffff;
            border: 1px solid #10a37f;
        }
        QPushButton#updateBannerBtn {
            background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #059669, stop:1 #10b981);
            color: #ffffff;
            font-weight: bold;
            font-size: )" << badgeFont << R"(px;
            border-radius: )" << radiusSm << R"(px;
            padding: )" << scalePx(4, font) << "px " << scalePx(12, font) << R"(px;
            border: 1px solid #34d399;
        }
        QPushButton#updateBannerBtn:hover {
            background: #10b981;
        }
        QPushButton#searchBtn {
            background-color: #242427;
            color: #d4d4d8;
            border: 1px solid #3f3f46;
            border-radius: )" << radiusSm << R"(px;
            padding: 0px;
            font-size: )" << font << R"(px;
        }
        QPushButton#searchBtn:hover {
            background-color: #333338;
            border: 1px solid #10b981;
        }
        QPushButton#searchCaseBtn, QPushButton#searchWholeWordBtn, QPushButton#searchRegexBtn {
            background-color: #202023;
            color: #a1a1aa;
            border: 1px solid #38383e;
            border-radius: )" << radiusSm << R"(px;
            padding: 0px;
            font-size: )" << smallFont << R"(px;
            font-weight: bold;
        }
        QPushButton#searchCaseBtn:hover, QPushButton#searchWholeWordBtn:hover, QPushButton#searchRegexBtn:hover {
            background-color: #2d2d33;
            color: #ffffff;
            border: 1px solid #52525b;
        }
        QPushButton#searchCaseBtn:checked, QPushButton#searchWholeWordBtn:checked, QPushButton#searchRegexBtn:checked {
            background-color: #064e3b;
            color: #34d399;
            border: 1px solid #10b981;
        }
        QSplitter::handle {
            background-color: #2b2b2b;
            width: 1px;
        }
        /* Buttons global focus & selection fix */
        QPushButton {
            outline: none;
        }
        QPushButton:focus, QPushButton:pressed {
            outline: none;
        }
        /* Sidebar (Left Side) */
        #sidebarWidget {
            background-color: #121212;
            border-right: 1px solid #282828;
        }
        QPushButton#newChatBtn {
            background-color: #242424;
            color: #ececec;
            border: 1px solid #383838;
            border-radius: )" << radiusMd << R"(px;
            padding: )" << padV << "px " << padH << R"(px;
            font-weight: 600;
            font-size: )" << font << R"(px;
            text-align: left;
            outline: none;
        }
        QPushButton#newChatBtn:hover {
            background-color: #303030;
        }
        QPushButton#newChatBtn:focus {
            outline: none;
            border: 1px solid #4a4a4a;
        }
        QListWidget#sessionList {
            background-color: transparent;
            border: none;
            outline: none;
            padding: )" << scalePx(4, font) << R"(px;
            font-size: )" << font << R"(px;
        }
        QListWidget#sessionList:focus {
            outline: none;
        }
        QListWidget#sessionList::item {
            padding: )" << padV << "px " << padH << R"(px;
            border-radius: )" << radiusSm << R"(px;
            margin-bottom: 2px;
            color: #b4b4b4;
            outline: none;
            white-space: nowrap;
            font-size: )" << font << R"(px;
        }
        QListWidget#sessionList::item:hover {
            background-color: #222222;
            color: #ffffff;
        }
        QListWidget#sessionList::item:selected {
            background-color: #2c2c2c;
            color: #ffffff;
            font-weight: 500;
            outline: none;
        }
        /* Title Search Bar in Top Bar */
        QLineEdit#titleSearchInput {
            background-color: #1c1c1f;
            border: 1px solid #38383f;
            border-radius: )" << radiusSm << R"(px;
            padding: )" << scalePx(4, font) << "px " << scalePx(8, font) << R"(px;
            color: #ececec;
            font-size: )" << font << R"(px;
            selection-background-color: #10a37f;
            selection-color: #ffffff;
        }
        QLineEdit#titleSearchInput:focus {
            border: 1px solid #10b981;
            background-color: #222227;
        }
        /* Chat View (Right Side) */
        QTextBrowser#chatBrowser {
            background-color: #171717;
            border: none;
            padding: )" << scalePx(16, font) << R"(px;
            selection-background-color: #264f78;
            selection-color: #ffffff;
            outline: none;
        }
        QTextBrowser#chatBrowser:focus {
            outline: none;
        }
        /* Input area */
        #inputContainer {
            background-color: #171717;
            border-top: 1px solid #282828;
            padding: )" << scalePx(12, font) << "px " << scalePx(16, font) << R"(px;
        }
        QTextEdit#promptInput {
            background-color: #242424;
            border: 1px solid #383838;
            border-radius: )" << radiusLg << R"(px;
            padding: )" << scalePx(10, font) << "px " << scalePx(14, font) << R"(px;
            color: #ffffff;
            font-size: )" << inputFont << R"(px;
            selection-background-color: #264f78;
            selection-color: #ffffff;
        }
        QTextEdit#promptInput:focus {
            border: 1px solid #555555;
            outline: none;
        }
        QPushButton#sendBtn {
            background-color: #10a37f;
            color: #ffffff;
            border: none;
            border-radius: )" << radiusMd << R"(px;
            padding: )" << scalePx(8, font) << "px " << scalePx(16, font) << R"(px;
            font-weight: 600;
            font-size: )" << font << R"(px;
            outline: none;
        }
        QPushButton#sendBtn:hover {
            background-color: #1a7f64;
        }
        QPushButton#sendBtn:disabled {
            background-color: #383838;
            color: #777777;
        }
        QPushButton#stopBtn {
            background-color: #ef4444;
            color: #ffffff;
            border: none;
            border-radius: )" << radiusMd << R"(px;
            padding: )" << scalePx(8, font) << "px " << scalePx(16, font) << R"(px;
            font-weight: 600;
            font-size: )" << font << R"(px;
            outline: none;
        }
        QPushButton#stopBtn:hover {
            background-color: #dc2626;
        }
        QPushButton#iconBtn {
            background-color: transparent;
            color: #b4b4b4;
            border: 1px solid #383838;
            border-radius: )" << radiusSm << R"(px;
            padding: )" << scalePx(6, font) << "px " << scalePx(10, font) << R"(px;
            font-size: )" << font << R"(px;
            outline: none;
        }
        QPushButton#iconBtn:hover {
            background-color: #262626;
            color: #ffffff;
        }
        QComboBox {
            background-color: #262626;
            border: 1px solid #383838;
            border-radius: )" << radiusSm << R"(px;
            padding: )" << scalePx(6, font) << "px " << scalePx(28, font) << "px " << scalePx(6, font) << "px " << scalePx(12, font) << R"(px;
            color: #ffffff;
            font-size: )" << font << R"(px;
            outline: none;
            combobox-popup: 0;
        }
        QComboBox:hover {
            border: 1px solid #555555;
            background-color: #2e2e2e;
        }
        QComboBox:focus {
            outline: none;
            border: 1px solid #10a37f;
        }
        QComboBox:disabled {
            background-color: #1c1c1e;
            border: 1px solid #2a2a2a;
            color: #6b7280;
        }
        QComboBox::drop-down {
            subcontrol-origin: padding;
            subcontrol-position: top right;
            width: )" << scalePx(24, font) << R"(px;
            border: none;
            background: transparent;
        }
        QComboBox QAbstractItemView {
            background-color: #202020;
            color: #ffffff;
            selection-background-color: #333333;
            selection-color: #ffffff;
            border: 1px solid #383838;
            outline: none;
            padding: )" << scalePx(4, font) << R"(px;
            font-size: )" << font << R"(px;
        }
        QComboBox QAbstractItemView::item {
            padding: )" << scalePx(6, font) << "px " << scalePx(10, font) << R"(px;
            min-height: )" << scalePx(20, font) << R"(px;
        }
        /* Checkboxes */
        QCheckBox {
            color: #d4d4d8;
            spacing: )" << scalePx(6, font) << R"(px;
            font-size: )" << font << R"(px;
            outline: none;
        }
        QCheckBox::indicator {
            width: )" << scalePx(15, font) << R"(px;
            height: )" << scalePx(15, font) << R"(px;
            border: 1px solid #52525b;
            border-radius: 4px;
            background-color: #202024;
        }
        QCheckBox::indicator:hover {
            border-color: #10a37f;
        }
        QCheckBox::indicator:checked {
            background-color: #10a37f;
            border: 1px solid #10a37f;
        }
        QCheckBox:checked {
            color: #10a37f;
            font-weight: 500;
        }
        /* Dark Scrollbars (Sidebar, Chat, Lists) */
        QScrollBar:vertical {
            background: #141414;
            width: 8px;
            margin: 0px;
            border: none;
        }
        QScrollBar:horizontal {
            background: #141414;
            height: 8px;
            margin: 0px;
            border: none;
        }
        QScrollBar::handle:vertical, QScrollBar::handle:horizontal {
            background: #383838;
            border-radius: 4px;
            min-height: 24px;
            min-width: 24px;
        }
        QScrollBar::handle:vertical:hover, QScrollBar::handle:horizontal:hover {
            background: #52525b;
        }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical,
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal {
            width: 0px;
            height: 0px;
            background: none;
            border: none;
        }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical,
        QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal {
            background: none;
        }
        QAbstractScrollArea::corner {
            background: #141414;
        }
        /* Mode Pills */
        QRadioButton {
            color: #b4b4b4;
            spacing: )" << scalePx(6, font) << R"(px;
            font-size: )" << font << R"(px;
            outline: none;
        }
        QRadioButton:focus {
            outline: none;
        }
        QRadioButton:checked {
            color: #10a37f;
            font-weight: bold;
        }
        QStatusBar {
            background-color: #121212;
            color: #888888;
            border-top: 1px solid #282828;
            font-size: )" << smallFont << R"(px;
        }
    )" << getDialogDarkStylesheet(font);
    return ss.str();
}

inline std::string getSettingsDialogStylesheet(int baseFontSize = 13) {
    int font = std::clamp(baseFontSize, 9, 32);
    int inputFont = font;
    int titleFont = scalePx(14, font);
    int padV = scalePx(8, font);
    int padH = scalePx(16, font);
    int radius = scalePx(6, font);

    std::ostringstream ss;
    ss << R"(
        QDialog {
            background-color: #1a1a20;
            color: #f4f4f5;
            font-family: "Noto Sans Devanagari", "Noto Sans", -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, "DejaVu Sans", "Liberation Sans", "Helvetica Neue", Arial, sans-serif;
            font-size: )" << font << R"(px;
        }
        QFrame#settingsRootFrame {
            background-color: #1a1a20;
            border: 2px solid #5a5a6e;
            border-radius: 0px;
        }
        QWidget {
            color: #f4f4f5;
            font-family: "Noto Sans Devanagari", "Noto Sans", -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, "DejaVu Sans", "Liberation Sans", "Helvetica Neue", Arial, sans-serif;
            font-size: )" << font << R"(px;
        }
        /* Tab Widget Styling */
        QTabWidget::pane {
            border: 1px solid #383842;
            background-color: #141418;
            border-radius: 6px;
            top: -1px;
            padding: 8px;
        }
        QTabBar::tab {
            background-color: #242429;
            color: #a1a1aa;
            border: 1px solid #383842;
            border-bottom: none;
            border-top-left-radius: 6px;
            border-top-right-radius: 6px;
            padding: 9px 20px;
            min-height: 20px;
            margin-right: 4px;
            margin-top: 3px;
            font-weight: 500;
            font-size: )" << font << R"(px;
        }
        QTabBar::tab:selected {
            background-color: #141418;
            color: #ffffff;
            border: 1px solid #383842;
            border-bottom: 1px solid #141418;
            border-top: 2px solid #10b981;
            margin-top: 0px;
            font-weight: 600;
        }
        QTabBar::tab:hover:!selected {
            background-color: #2d2d34;
            color: #ffffff;
        }

        /* Group Box Styling */
        QGroupBox {
            background-color: #18181e;
            border: 1px solid #383844;
            border-radius: 8px;
            margin-top: 14px;
            padding-top: 16px;
            padding-bottom: 12px;
            padding-left: 14px;
            padding-right: 14px;
            font-weight: 600;
            font-size: )" << titleFont << R"(px;
            color: #f4f4f5;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            subcontrol-position: top left;
            left: 14px;
            padding: 0 6px;
            background-color: #18181e;
            color: #f4f4f5;
        }
        QGroupBox#dangerGroup {
            background-color: #221314;
            border: 1px solid #991b1b;
            border-radius: 8px;
            margin-top: 14px;
            padding-top: 16px;
            padding-bottom: 12px;
            padding-left: 14px;
            padding-right: 14px;
            font-weight: 600;
            font-size: )" << titleFont << R"(px;
            color: #f87171;
        }
        QGroupBox#dangerGroup::title {
            subcontrol-origin: margin;
            subcontrol-position: top left;
            left: 14px;
            padding: 0 6px;
            background-color: #221314;
            color: #ef4444;
            font-weight: 600;
        }

        /* Labels */
        QLabel {
            color: #e4e4e7;
            font-size: )" << font << R"(px;
        }
        QLabel#descLabel {
            color: #d1d5db;
            font-size: )" << font << R"(px;
            line-height: 1.4;
        }
        QLabel#dangerDescLabel {
            color: #fca5a5;
            font-size: )" << font << R"(px;
            font-weight: normal;
            line-height: 1.4;
        }

        /* Form Inputs */
        QLineEdit, QTextEdit, QSpinBox {
            background-color: #18181b;
            border: 1px solid #3f3f46;
            border-radius: 6px;
            padding: 7px 10px;
            color: #ffffff;
            font-size: )" << inputFont << R"(px;
            selection-background-color: #2563eb;
            selection-color: #ffffff;
        }
        QLineEdit:focus, QTextEdit:focus, QSpinBox:focus {
            border: 1px solid #10b981;
            outline: none;
        }

        /* Combo Boxes */
        QComboBox {
            background-color: #18181b;
            border: 1px solid #3f3f46;
            border-radius: 6px;
            padding: 7px 28px 7px 12px;
            color: #ffffff;
            font-size: )" << font << R"(px;
            combobox-popup: 0;
        }
        QComboBox:hover {
            border: 1px solid #6b7280;
            background-color: #202024;
        }
        QComboBox:focus {
            border: 1px solid #10b981;
            outline: none;
        }
        QComboBox:disabled {
            background-color: #141417;
            border: 1px solid #27272a;
            color: #6b7280;
        }
        QComboBox::drop-down {
            subcontrol-origin: padding;
            subcontrol-position: top right;
            width: 24px;
            border: none;
            background: transparent;
        }
        QComboBox QAbstractItemView {
            background-color: #27272a;
            color: #ffffff;
            selection-background-color: #3f3f46;
            selection-color: #ffffff;
            border: 1px solid #4b5563;
            outline: none;
            padding: 4px;
            font-size: )" << font << R"(px;
        }
        QComboBox QAbstractItemView::item {
            padding: 6px 10px;
            min-height: 20px;
        }

        /* General Buttons */
        QPushButton {
            background-color: #27272a;
            color: #ffffff;
            border: 1px solid #4b5563;
            border-radius: )" << radius << R"(px;
            padding: )" << padV << "px " << padH << R"(px;
            font-size: )" << font << R"(px;
            font-weight: 500;
            outline: none;
        }
        QPushButton:hover {
            background-color: #3f3f46;
            border-color: #6b7280;
            color: #ffffff;
        }
        QPushButton:pressed {
            background-color: #18181b;
        }

        /* Action Buttons (Import / Export / Zoom) */
        QPushButton#actionBtn {
            background-color: #2d3139;
            color: #ffffff;
            border: 1px solid #525a68;
            border-radius: 6px;
            padding: 9px 16px;
            font-weight: 600;
            font-size: )" << font << R"(px;
        }
        QPushButton#actionBtn:hover {
            background-color: #3d434f;
            border-color: #717d91;
            color: #ffffff;
        }
        QPushButton#actionBtn:pressed {
            background-color: #20242b;
        }

        /* Primary Green Button (Save Settings) */
        QPushButton#primaryBtn {
            background-color: #10a37f;
            color: #ffffff;
            border: 1px solid #059669;
            border-radius: 6px;
            padding: 8px 20px;
            font-weight: 600;
            font-size: )" << font << R"(px;
        }
        QPushButton#primaryBtn:hover {
            background-color: #059669;
        }
        QPushButton#primaryBtn:pressed {
            background-color: #047857;
        }

        /* Danger Red Button */
        QPushButton#dangerBtn {
            background-color: #b91c1c;
            color: #ffffff;
            border: 1px solid #dc2626;
            border-radius: 6px;
            padding: 10px 18px;
            font-weight: 600;
            font-size: )" << font << R"(px;
        }
        QPushButton#dangerBtn:hover {
            background-color: #dc2626;
        }
        QPushButton#dangerBtn:pressed {
            background-color: #991b1b;
        }

        /* Checkbox & Slider */
        QCheckBox {
            color: #e4e4e7;
            spacing: 8px;
            font-size: )" << font << R"(px;
        }
        QCheckBox::indicator {
            width: 15px;
            height: 15px;
            border: 1px solid #52525b;
            border-radius: 4px;
            background-color: #18181b;
        }
        QCheckBox::indicator:hover {
            border-color: #10a37f;
        }
        QCheckBox::indicator:checked {
            background-color: #10a37f;
            border: 1px solid #10a37f;
        }
        QSlider::groove:horizontal {
            height: 6px;
            background: #3f3f46;
            border-radius: 3px;
        }
        QSlider::sub-page:horizontal {
            background: #10a37f;
            border-radius: 3px;
        }
        QSlider::handle:horizontal {
            background: #ffffff;
            width: 16px;
            margin-top: -5px;
            margin-bottom: -5px;
            border-radius: 8px;
        }

        /* Scroll Area & Scrollbar */
        QScrollArea, QScrollArea > QWidget > QWidget {
            background-color: transparent;
            border: none;
        }
        QScrollBar:horizontal {
            height: 0px;
        }
        QScrollBar:vertical {
            background-color: transparent;
            width: 8px;
            margin: 0px;
        }
        QScrollBar::handle:vertical {
            background-color: #3f3f46;
            min-height: 20px;
            border-radius: 4px;
        }
        QScrollBar::handle:vertical:hover {
            background-color: #52525b;
        }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
            height: 0px;
        }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
            background: none;
        }
    )" << getDialogDarkStylesheet(font);
    return ss.str();
}

inline std::string getChatDocumentCss(int baseFontSize = 13) {
    int font = std::clamp(baseFontSize, 9, 32);
    int fontUser = font;
    int fontAssistant = font;
    int fontCode = font;
    int fontInline = std::max(9, font - 1);
    int fontAvatar = std::max(11, font);
    int fontTime = std::max(9, font - 3);
    int fontShellTitle = std::max(11, font);
    int fontShellCmd = font;
    int fontShellOutput = std::max(9, font - 1);

    std::ostringstream css;
    css << "body {\n"
        << "    font-family: 'Noto Sans Devanagari', 'Noto Sans', -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, 'DejaVu Sans', 'Liberation Sans', Helvetica, Arial, sans-serif;\n"
        << "    background-color: #171717;\n"
        << "    color: #ececec;\n"
        << "    margin: 0;\n"
        << "    padding: 14px;\n"
        << "    line-height: 1.6;\n"
        << "    font-size: " << font << "px;\n"
        << "}\n"
        << ".message-row {\n"
        << "    margin-bottom: 22px;\n"
        << "}\n"
        << ".user-row {\n"
        << "    padding: 4px 10px;\n"
        << "    margin-bottom: 18px;\n"
        << "}\n"
        << ".user-text {\n"
        << "    color: #f4f4f5;\n"
        << "    font-size: " << fontUser << "px;\n"
        << "    line-height: 1.6;\n"
        << "}\n"
        << ".assistant-bubble {\n"
        << "    background-color: transparent;\n"
        << "    border: none;\n"
        << "    padding: 4px 10px;\n"
        << "    margin-right: 20px;\n"
        << "    margin-bottom: 8px;\n"
        << "    font-size: " << fontAssistant << "px;\n"
        << "    color: #ececec;\n"
        << "}\n"
        << ".avatar-label {\n"
        << "    font-weight: 700;\n"
        << "    font-size: " << fontAvatar << "px;\n"
        << "    margin-bottom: 8px;\n"
        << "    letter-spacing: 0.2px;\n"
        << "}\n"
        << ".avatar-user {\n"
        << "    color: #60a5fa;\n"
        << "}\n"
        << ".avatar-assistant {\n"
        << "    color: #10a37f;\n"
        << "}\n"
        << ".avatar-icon {\n"
        << "    font-size: 1.1em;\n"
        << "    margin-right: 4px;\n"
        << "}\n"
        << ".time-label {\n"
        << "    font-size: " << fontTime << "px;\n"
        << "    font-weight: normal;\n"
        << "    color: #71717a;\n"
        << "    margin-left: 8px;\n"
        << "}\n"
        << ".code-card {\n"
        << "    background-color: #0d0d0d;\n"
        << "    border: 1px solid #333333;\n"
        << "    border-radius: 8px;\n"
        << "    margin: 14px 0;\n"
        << "}\n"
        << ".code-header {\n"
        << "    background-color: #262626;\n"
        << "    color: #d4d4d8;\n"
        << "    font-size: " << fontTime << "px;\n"
        << "    font-family: 'Noto Sans Devanagari', 'Noto Sans', -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, 'DejaVu Sans', monospace;\n"
        << "    font-weight: 600;\n"
        << "    padding: 6px 12px;\n"
        << "    border-bottom: 1px solid #333333;\n"
        << "    border-top-left-radius: 8px;\n"
        << "    border-top-right-radius: 8px;\n"
        << "}\n"
        << ".code-lang {\n"
        << "    color: #a1a1aa;\n"
        << "    text-transform: uppercase;\n"
        << "    font-weight: 700;\n"
        << "    letter-spacing: 0.5px;\n"
        << "}\n"
        << ".copy-btn-link {\n"
        << "    color: #e4e4e7;\n"
        << "    background-color: #383838;\n"
        << "    text-decoration: none;\n"
        << "    font-size: " << fontTime << "px;\n"
        << "    font-weight: 600;\n"
        << "    padding: 3px 8px;\n"
        << "    border-radius: 4px;\n"
        << "    outline: none;\n"
        << "}\n"
        << ".copy-btn-link:hover {\n"
        << "    background-color: #4a4a4a;\n"
        << "    color: #ffffff;\n"
        << "}\n"
        << ".code-body-cell {\n"
        << "    background-color: #0d0d0d;\n"
        << "    padding: 12px 16px;\n"
        << "}\n"
        << ".code-body {\n"
        << "    background-color: transparent;\n"
        << "    padding: 0;\n"
        << "    margin: 0;\n"
        << "    font-family: 'Fira Code', 'JetBrains Mono', Consolas, 'Courier New', monospace;\n"
        << "    font-size: " << fontCode << "px;\n"
        << "    color: #38bdf8;\n"
        << "    white-space: pre-wrap;\n"
        << "    line-height: 1.5;\n"
        << "}\n"
        << ".inline-code {\n"
        << "    background-color: #27272a;\n"
        << "    color: #f43f5e;\n"
        << "    padding: 2px 6px;\n"
        << "    border-radius: 4px;\n"
        << "    font-family: monospace;\n"
        << "    font-size: " << fontInline << "px;\n"
        << "}\n"
        << ".md-p {\n"
        << "    margin: 0 0 10px 0;\n"
        << "    line-height: 1.6;\n"
        << "}\n"
        << ".md-h1 {\n"
        << "    font-size: 1.4em;\n"
        << "    font-weight: 700;\n"
        << "    color: #ffffff;\n"
        << "    margin: 16px 0 8px 0;\n"
        << "    border-bottom: 1px solid #333;\n"
        << "    padding-bottom: 4px;\n"
        << "}\n"
        << ".md-h2 {\n"
        << "    font-size: 1.25em;\n"
        << "    font-weight: 600;\n"
        << "    color: #f4f4f5;\n"
        << "    margin: 14px 0 6px 0;\n"
        << "}\n"
        << ".md-h3 {\n"
        << "    font-size: 1.1em;\n"
        << "    font-weight: 600;\n"
        << "    color: #e4e4e7;\n"
        << "    margin: 12px 0 4px 0;\n"
        << "}\n"
        << ".md-h4 {\n"
        << "    font-size: 1.0em;\n"
        << "    font-weight: 600;\n"
        << "    color: #d4d4d8;\n"
        << "    margin: 10px 0 4px 0;\n"
        << "}\n"
        << ".md-ul, .md-ol {\n"
        << "    margin: 6px 0 10px 24px;\n"
        << "    padding-left: 0;\n"
        << "}\n"
        << ".md-li {\n"
        << "    margin-bottom: 4px;\n"
        << "    line-height: 1.5;\n"
        << "}\n"
        << ".md-quote {\n"
        << "    border-left: 3px solid #10a37f;\n"
        << "    background-color: #1a2520;\n"
        << "    margin: 10px 0;\n"
        << "    padding: 8px 14px;\n"
        << "    border-radius: 0 6px 6px 0;\n"
        << "    color: #d1fae5;\n"
        << "}\n"
        << ".md-hr {\n"
        << "    border: 0;\n"
        << "    border-top: 1px solid #333;\n"
        << "    margin: 16px 0;\n"
        << "}\n"
        << ".md-table {\n"
        << "    border-collapse: collapse;\n"
        << "    width: 100%;\n"
        << "    margin: 12px 0;\n"
        << "}\n"
        << ".md-table th {\n"
        << "    background-color: #27272a;\n"
        << "    color: #ffffff;\n"
        << "    font-weight: 600;\n"
        << "    border: 1px solid #3f3f46;\n"
        << "    padding: 8px 12px;\n"
        << "    text-align: left;\n"
        << "}\n"
        << ".md-table td {\n"
        << "    border: 1px solid #3f3f46;\n"
        << "    padding: 7px 12px;\n"
        << "    color: #e4e4e7;\n"
        << "}\n"
        << ".md-table tr:nth-child(even) {\n"
        << "    background-color: #18181b;\n"
        << "}\n"
        << ".shell-box {\n"
        << "    background-color: #141414;\n"
        << "    border: 1px solid #f59e0b;\n"
        << "    border-radius: 8px;\n"
        << "    margin: 12px 0;\n"
        << "}\n"
        << ".shell-cell {\n"
        << "    background-color: #141414;\n"
        << "    padding: 12px 14px;\n"
        << "}\n"
        << ".shell-title {\n"
        << "    color: #f59e0b;\n"
        << "    font-weight: bold;\n"
        << "    font-size: " << fontShellTitle << "px;\n"
        << "    margin-bottom: 6px;\n"
        << "}\n"
        << ".shell-cmd {\n"
        << "    font-family: monospace;\n"
        << "    color: #fef08a;\n"
        << "    background-color: #202020;\n"
        << "    padding: 8px 12px;\n"
        << "    border-radius: 4px;\n"
        << "    white-space: pre-wrap;\n"
        << "    font-size: " << fontShellCmd << "px;\n"
        << "}\n"
        << ".shell-output {\n"
        << "    background-color: #000000;\n"
        << "    color: #a8a29e;\n"
        << "    font-family: monospace;\n"
        << "    padding: 8px 12px;\n"
        << "    margin-top: 8px;\n"
        << "    border-radius: 4px;\n"
        << "    white-space: pre-wrap;\n"
        << "    font-size: " << fontShellOutput << "px;\n"
        << "}\n"
        << "a {\n"
        << "    text-decoration: none;\n"
        << "    outline: none;\n"
        << "}\n"
        << "a:focus, a:active {\n"
        << "    outline: none;\n"
        << "}\n";
    return css.str();
}

} // namespace ulwai::ui
