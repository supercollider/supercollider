/*
    SuperCollider Qt IDE
    Copyright (c) 2012 Jakob Leben & Tim Blechmann
    http://www.audiosynth.com

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301  USA
*/

#ifdef SC_USE_QTWEBENGINE

#    define QT_NO_DEBUG_OUTPUT
#    include "help_browser.hpp"
#    include "main_window.hpp"
#    include "../core/sc_process.hpp"
#    include "../core/main.hpp"
#    include "../core/util/overriding_action.hpp"
#    include "QtCollider/widgets/web_page.hpp"
#    include "QtCollider/hacks/hacks_qt.hpp"
#    include <SC_Filesystem.hpp>
#    include "standard_dirs.hpp"

#    include <qvariant.h>
#    include <QVBoxLayout>
#    include <QToolBar>
#    include <QAction>
#    include <QMenu>
#    include <QStyle>
#    include <QShortcut>
#    include <QApplication>
#    include <QScreen>
#    include <QWindow>
#    include <QDebug>
#    include <QKeyEvent>

#    include <QWebEngineScript>
#    include <QWebEngineScriptCollection>
#    include <QWebEngineSettings>
#    include <QWebEngineProfile>
#    if (QT_VERSION < QT_VERSION_CHECK(6, 2, 0))
#        include <QWebEngineContextMenuData>
#    else
#        include <QWebEngineContextMenuRequest>
#    endif

#    ifdef Q_OS_MAC
#        include <QStyleFactory> // QStyleFactory::create, see below
#    endif

namespace ScIDE {

using namespace QtCollider;

HelpBrowser::HelpBrowser(QWidget* parent): QWidget(parent) {
    QRect availableScreenRect = qApp->primaryScreen()->availableGeometry();
    mSizeHint = QSize(availableScreenRect.width() * 0.4, availableScreenRect.height() * 0.7);

    // provide custom profile for WebView so LocalStorage is indeed persistent
    auto const profile = new QWebEngineProfile("sc-qt-ide", this);
    profile->settings()->setAttribute(QWebEngineSettings::LocalStorageEnabled, true);
    profile->setPersistentStoragePath(standardDirectory(ScConfigUserDir) + "/webengine-cache");
    profile->setPersistentCookiesPolicy(QWebEngineProfile::ForcePersistentCookies);

    // setPage does not take ownership of webPage; it must be deleted manually later (see below)
    mWebView = new WebView(this, profile);
    mWebView->setContextMenuPolicy(Qt::CustomContextMenu);

    // Set the style's standard palette to avoid system's palette incoherencies
    // get in the way of rendering web pages
    mWebView->setPalette(style()->standardPalette());

#    ifdef Q_OS_MAC
    // On macOS, checkboxes unwantedly appear in the top left-hand corner.
    // See QTBUG-43366, 43070, and 42948. The workaround is to set style to fusion.
    mWebView->setStyle(QStyleFactory::create("Fusion"));
#    endif

    mWebView->installEventFilter(this);

    mLoadProgressIndicator = new LoadProgressIndicator;
    mLoadProgressIndicator->setIndent(10);

    QVBoxLayout* layout = new QVBoxLayout;
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(mWebView);
    setLayout(layout);

    connect(mWebView, &WebView::loadStarted, mLoadProgressIndicator, [=]() { mLoadProgressIndicator->start(); });
    connect(mWebView, &WebView::loadFinished, this, &HelpBrowser::onPageLoad);
    connect(mWebView, &WebView::customContextMenuRequested, this, &HelpBrowser::onContextMenuRequest);

    mWebView->setOverrideNavigation(true);
    connect(mWebView->page(), SIGNAL(navigationRequested(const QUrl&, QWebEnginePage::NavigationType, bool)), this,
            SLOT(onLinkClicked(const QUrl&, QWebEnginePage::NavigationType, bool)));
    mWebView->setDelegateReload(true);
    connect(mWebView->page()->action(QWebEnginePage::Reload), &QAction::triggered, this, &HelpBrowser::onReload);
    connect(mWebView, &WebView::jsConsoleMsg, this, &HelpBrowser::onJsConsoleMsg);

    ScProcess* scProcess = Main::scProcess();
    connect(scProcess, &ScProcess::response, this, &HelpBrowser::onScResponse);
#    if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    // use old connect style b/c of problems regarding overloaded signal which is resolved in Qt6
    connect(scProcess, SIGNAL(finished(int)), mLoadProgressIndicator, SLOT(stop()));
#    else
    connect(scProcess, &ScProcess::finished, mLoadProgressIndicator, &LoadProgressIndicator::stop);
#    endif
    // FIXME: should actually respond to class library shutdown, but we don't have that signal
    connect(scProcess, &ScProcess::classLibraryRecompiled, mLoadProgressIndicator, &LoadProgressIndicator::stop);

    // Delete the help browser's page to avoid an assert/crash during shutdown. See QTBUG-56441, QTBUG-50160.
    // Note that putting this in the destructor doesn't work.
    connect(QApplication::instance(), &QApplication::aboutToQuit, [this]() { delete mWebView->page(); });

    createActions();

    applySettings(Main::settings());

    mWebView->settings()->setAttribute(QWebEngineSettings::JavascriptCanAccessClipboard, true);

    setFocusProxy(mWebView);
}

void HelpBrowser::onPageLoad() {
    mLoadProgressIndicator->stop();
    // add these actions to weview's renderer, to capture shift+enter and possibly other swallowed shortcuts
    static_cast<OverridingAction*>(mActions[EvaluateRegion])->addToWidget(mWebView->focusProxy());
    static_cast<OverridingAction*>(mActions[Evaluate])->addToWidget(mWebView->focusProxy());
    static_cast<OverridingAction*>(mActions[ZoomIn])->addToWidget(mWebView->focusProxy());
    static_cast<OverridingAction*>(mActions[ZoomOut])->addToWidget(mWebView->focusProxy());
    static_cast<OverridingAction*>(mActions[ResetZoom])->addToWidget(mWebView->focusProxy());
    static_cast<OverridingAction*>(mActions[Reload])->addToWidget(mWebView->focusProxy());
    static_cast<OverridingAction*>(mActions[Back])->addToWidget(mWebView->focusProxy());
    static_cast<OverridingAction*>(mActions[Forward])->addToWidget(mWebView->focusProxy());
}

void HelpBrowser::createActions() {
    QAction* action;
    OverridingAction* ovrAction;

    mActions[GoHome] = action = new QAction(tr("Home"), this);
    connect(action, &QAction::triggered, this, &HelpBrowser::goHome);

    mActions[DocClose] = ovrAction = new OverridingAction(tr("Close"), this);
    connect(ovrAction, &QAction::triggered, this, &HelpBrowser::closeDocument);
    ovrAction->addToWidget(this);

    mActions[ZoomIn] = ovrAction = new OverridingAction(tr("Zoom In"), this);
    connect(ovrAction, &QAction::triggered, this, &HelpBrowser::zoomIn);
    ovrAction->addToWidget(this);

    mActions[ZoomOut] = ovrAction = new OverridingAction(tr("Zoom Out"), this);
    connect(ovrAction, &QAction::triggered, this, &HelpBrowser::zoomOut);
    ovrAction->addToWidget(this);

    mActions[ResetZoom] = ovrAction = new OverridingAction(tr("Reset Zoom"), this);
    connect(ovrAction, &QAction::triggered, this, &HelpBrowser::resetZoom);
    ovrAction->addToWidget(this);

    // eval actions are added to mWebView->focusProxy() in onPageLoad()
    mActions[Evaluate] = ovrAction = new OverridingAction(tr("Evaluate as Code"), this);
    connect(ovrAction, &QAction::triggered, this, &HelpBrowser::evaluateSelection);
    mActions[EvaluateRegion] = new OverridingAction(tr("Evaluate as Code Region"), this);
    connect(mActions[EvaluateRegion], &OverridingAction::triggered, this, [=]() { this->evaluateSelection(true); });
    // For the sake of display:
    mWebView->pageAction(QWebEnginePage::Copy)->setShortcut(QKeySequence::Copy);
    mWebView->pageAction(QWebEnginePage::Paste)->setShortcut(QKeySequence::Paste);

    // proxy page actions to avoid shortcuts conflicts with main window
    // note that we assign shortcuts here as they don't depend on IDE settings
    auto proxyPageAction = [this](QAction* pageAction) {
        // OverridingAction limits shortcut context to this widget
        auto ovrAction = new OverridingAction(pageAction->icon(), pageAction->text(), this);
        connect(ovrAction, &OverridingAction::triggered, pageAction, &QAction::trigger);
        // disable pageAction shortcut and assign it to ovrAction instead
        ovrAction->setShortcut(pageAction->shortcut());
        pageAction->setShortcut(QKeySequence());
        ovrAction->addToWidget(this);
        return ovrAction;
    };
    mActions[Back] = proxyPageAction(mWebView->pageAction(QWebEnginePage::Back));
    mActions[Forward] = proxyPageAction(mWebView->pageAction(QWebEnginePage::Forward));
    mActions[Reload] = proxyPageAction(mWebView->pageAction(QWebEnginePage::Reload));

    // Explicitly set Ctrl+R for Reload to capture the event before it bubbles up
    // to the IDE's Find/Replace, especially on Windows where Qt's default Refresh
    // sequence might just be F5 and not catch Ctrl+R.
    QList<QKeySequence> reloadShortcuts;
    reloadShortcuts.append(QKeySequence::Refresh);
    reloadShortcuts.append(QKeySequence("Ctrl+R"));
    mActions[Reload]->setShortcuts(reloadShortcuts);
}

void HelpBrowser::applySettings(Settings::Manager* settings) {
    settings->beginGroup("IDE/shortcuts");

    mActions[DocClose]->setShortcut(settings->shortcut("ide-document-close"));

    QList<QKeySequence> zoomInShortcuts;
    zoomInShortcuts.append(QKeySequence::ZoomIn);

#    ifdef Q_OS_MAC
    zoomInShortcuts.append(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Equal));
#    else
    zoomInShortcuts.append(QKeySequence(Qt::CTRL | Qt::Key_Equal));
#    endif

    mActions[ZoomIn]->setShortcuts(zoomInShortcuts);

    mActions[ZoomOut]->setShortcut(QKeySequence::ZoomOut);
    mActions[ResetZoom]->setShortcut(settings->shortcut("editor-reset-font-size"));

    QList<QKeySequence> evalShortcuts;
    evalShortcuts.append(settings->shortcut("editor-eval-line"));
    evalShortcuts.append(QKeySequence(Qt::Key_Enter));
    mActions[Evaluate]->setShortcuts(evalShortcuts);
    mActions[EvaluateRegion]->setShortcut(settings->shortcut("editor-eval-smart"));

    settings->endGroup();

    QString codeFontFamily = settings->codeFont().family();
    mWebView->settings()->setFontFamily(QWebEngineSettings::FixedFont, codeFontFamily);

    settings->beginGroup("IDE/editor");
    if (settings->value("syncThemeWithDocs").toBool()) {
        auto themeName = settings->value("theme").toString();
        setDocsTheme(themeName);
    } else {
        clearDocThemeSync();
    }
    settings->endGroup();
}

const static char* SCDOC_THEME_SCRIPT = "setScdocTheme";

/**
 * Injects a script which gets executed every time a page gets loaded.
 * The scdoc.js script picks up the set name.
 *
 * @param themeName as in scdoc.js - both, qt names and js names, are synchronized
 */
void HelpBrowser::setDocsTheme(const QString& themeName) {
    auto& scripts = mWebView->page()->scripts();

    // check if script already exists - if so, remove it in order to avoid multiple scripts
    // which stack up the color which should be set
#    if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    for (const auto& script : scripts.findScripts(SCDOC_THEME_SCRIPT))
#    else
    for (const auto& script : scripts.find(SCDOC_THEME_SCRIPT))
#    endif
        scripts.remove(script);

    QWebEngineScript script;
    script.setName(SCDOC_THEME_SCRIPT);
    script.setInjectionPoint(QWebEngineScript::DocumentCreation);
    script.setWorldId(QWebEngineScript::MainWorld);
    script.setRunsOnSubFrames(false);
    script.setSourceCode(QStringLiteral("window.scIdeDocsTheme = \"%1\";").arg(themeName));

    scripts.insert(script);

    // now call the script in case the website is already open. we will also reload such that the navbar can update
    mWebView->page()->runJavaScript(QStringLiteral("window.scIdeDocsTheme = \"%1\";"
                                                   "if(typeof applyTheme === 'function') applyTheme();"
                                                   "window.location.reload();")
                                        .arg(themeName));
}

/**
 * Remove any script which would inject a theme name so no syncing / enforcing of a style occurs.
 */
void HelpBrowser::clearDocThemeSync() {
    auto& scripts = mWebView->page()->scripts();

    // check if script already exists - if so, remove it in order to avoid multiple scripts
#    if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    for (const auto& script : scripts.findScripts(SCDOC_THEME_SCRIPT))
#    else
    for (const auto& script : scripts.find(SCDOC_THEME_SCRIPT))
#    endif
        scripts.remove(script);

    // we need to reload b/c the navbar changes
    mWebView->page()->runJavaScript("delete window.scIdeDocsTheme;"
                                    "window.location.reload();");
}

void HelpBrowser::goHome() {
    static QString code("HelpBrowser.goHome");
    sendRequest(code);
}

void HelpBrowser::closeDocument() { MainWindow::instance()->helpBrowserDocklet()->close(); }

/// Escapes double quotes; used for strings sent to interpreter.
static inline QString escapeDoubleQuotes(const QString& s) { return QString { s }.replace('\"', "\\\""); }

void HelpBrowser::gotoHelpFor(const QString& symbol) {
    QString escaped = escapeDoubleQuotes(symbol);
    QString code = QStringLiteral("HelpBrowser.openHelpFor(\"%1\")").arg(escaped);
    sendRequest(code);
}

void HelpBrowser::gotoHelpForMethod(const QString& className, const QString& methodName) {
    QString escapedClass = escapeDoubleQuotes(className);
    QString escapedMethod = escapeDoubleQuotes(methodName);

    QString code =
        QStringLiteral("HelpBrowser.openHelpForMethod( %1.findMethod(\\%2) )").arg(escapedClass, escapedMethod);
    sendRequest(code);
}

void HelpBrowser::gotoUrl(const QString& url) {
    sendRequest(QStringLiteral("HelpBrowser.goTo(\"%1\")").arg(escapeDoubleQuotes(url)));
}

void HelpBrowser::gotoHelpPath(const QString& path) {
    sendRequest(QStringLiteral("HelpBrowser.goTo(SCDoc.helpTargetUrl ++ \"/%1\")").arg(escapeDoubleQuotes(path)));
}

void HelpBrowser::onLinkClicked(const QUrl& url, QWebEnginePage::NavigationType type, bool isMainFrame) {
    qDebug() << "link clicked:" << url;

    static const QStringList nonHelpFileExtensions = QStringList() << ".sc"
                                                                   << ".scd"
                                                                   << ".schelp"
                                                                   << ".txt"
                                                                   << ".rtf";
    static const QString fileScheme("file");

    QString urlString = escapeDoubleQuotes(url.toString());

    foreach (const QString& extension, nonHelpFileExtensions) {
        if (urlString.endsWith(extension)) {
            if (QURL_IS_LOCAL_FILE(url)) {
                Main::documentManager()->open(url.toLocalFile(), -1, 0, false);
                return;
            }
            break;
        }
    }

    sendRequest(QStringLiteral("HelpBrowser.goTo(\"%1\")").arg(urlString));
}

void HelpBrowser::onReload() { onLinkClicked(mWebView->url(), QWebEnginePage::NavigationTypeReload, true); }

void HelpBrowser::zoomIn() {
    qreal zoomFactor = mWebView->zoomFactor();
    zoomFactor = qMin(zoomFactor + 0.1, 2.0);
    mWebView->setZoomFactor(zoomFactor);
}

void HelpBrowser::zoomOut() {
    qreal zoomFactor = mWebView->zoomFactor();
    zoomFactor = qMax(zoomFactor - 0.1, 0.1);
    mWebView->setZoomFactor(zoomFactor);
}

void HelpBrowser::resetZoom() { mWebView->setZoomFactor(1.0); }

void HelpBrowser::findText(const QString& text, bool backwards) {
    QWebEnginePage::FindFlags flags;
    if (backwards)
        flags |= QWebEnginePage::FindBackward;
    mWebView->findText(text, backwards);
}

bool HelpBrowser::helpBrowserHasFocus() const {
    QWidget* focused = QApplication::focusWidget();

    while (focused) {
        if (focused == mWebView) {
            return true;
        }
        focused = qobject_cast<QWidget*>(focused->parent());
    }

    return false;
}

bool HelpBrowser::eventFilter(QObject* object, QEvent* event) {
    if (object == mWebView) {
        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            QMouseEvent* mouseEvent = static_cast<QMouseEvent*>(event);
            switch (mouseEvent->button()) {
            case Qt::XButton1:
                mWebView->triggerPageAction(QWebEnginePage::Back);
                return true;
            case Qt::XButton2:
                mWebView->triggerPageAction(QWebEnginePage::Forward);
                return true;
            default:
                break;
            }
            break;
        }
        default:
            break;
        }
    }
    return false;
}

void HelpBrowser::sendRequest(const QString& code) {
    ScProcess* scProcess = Main::scProcess();
    if (scProcess->state() == QProcess::NotRunning) {
        qDebug() << "HelpBrowser: aborting request - sclang not running.";
        MainWindow::instance()->showStatusMessage(tr("Can not use help - interpreter not running!"));
        return;
    }

    qDebug() << "sending request...";
    mLoadProgressIndicator->start(tr("Sending request"));
    Main::scProcess()->evaluateCode(code, true);
}

void HelpBrowser::onScResponse(const QString& command, const QString& data) {
    const QString openHelpUrlString = "openHelpUrl";

    if (command != openHelpUrlString)
        return;

    qDebug() << "HelpBrowser: got response:" << data;

    mLoadProgressIndicator->stop();

    QString urlString = data;
    // undress YAML string:
    urlString.remove(0, 1).chop(1);

    mWebView->load(urlString);

    HelpBrowserDocklet* helpDock = MainWindow::instance()->helpBrowserDocklet();

    emit urlChanged();
}

void HelpBrowser::evaluateSelection(bool evaluateRegion) {
    static const QString jsSelectLine("selectLine()");
    static const QString jsSelectRegion("selectRegion()");

    mWebView->page()->runJavaScript("window.getSelection().toString()", [this, evaluateRegion](const QVariant& res) {
        QString selection = res.toString();
        if (!selection.isEmpty()) {
            Main::scProcess()->evaluateCode(selection);
        } else {
            mWebView->page()->runJavaScript(evaluateRegion ? jsSelectRegion : jsSelectLine, [](QVariant res) {
                QString selectionResult = res.toString();
                if (!selectionResult.isEmpty()) {
                    Main::scProcess()->evaluateCode(selectionResult);
                }
            });
        }
    });
}

void HelpBrowser::onJsConsoleMsg(const QString& arg1, int arg2, const QString& arg3) {
    qWarning() << "*** JavaScript Message:" << arg1;
    qWarning() << "* line:" << arg2;
    qWarning() << "* source ID:" << arg3;
}

void HelpBrowser::onContextMenuRequest(const QPoint& pos) {
    QMenu menu;

#    if (QT_VERSION < QT_VERSION_CHECK(6, 2, 0))
    const auto& contextData = mWebView->page()->contextMenuData();
    if (!contextData.linkUrl().isEmpty()) {
#    else
    const auto& contextData = mWebView->lastContextMenuRequest();
    if (!contextData->linkUrl().isEmpty()) {
#    endif
        menu.addAction(mWebView->pageAction(QWebEnginePage::CopyLinkToClipboard));
        menu.addSeparator();
    }

#    if (QT_VERSION < QT_VERSION_CHECK(6, 2, 0))
    if (contextData.isContentEditable() || !contextData.selectedText().isEmpty()) {
#    else
    if (contextData->isContentEditable() || !contextData->selectedText().isEmpty()) {
#    endif
        menu.addAction(mWebView->pageAction(QWebEnginePage::Copy));
#    if (QT_VERSION < QT_VERSION_CHECK(6, 2, 0))
        if (contextData.isContentEditable())
#    else
        if (contextData->isContentEditable())
#    endif
            menu.addAction(mWebView->pageAction(QWebEnginePage::Paste));

        menu.addSeparator();
    }

    menu.addAction(mActions[Back]);
    menu.addAction(mActions[Forward]);
    menu.addAction(mActions[Reload]);

#    if (QT_VERSION < QT_VERSION_CHECK(6, 2, 0))
    if (contextData.selectedText().isEmpty())
#    else
    if (contextData->selectedText().isEmpty())
#    endif
        menu.addAction(mActions[EvaluateRegion]);
    else
        menu.addAction(mActions[Evaluate]);

    menu.addSeparator();

    menu.addAction(mActions[Back]);
    menu.addAction(mActions[Forward]);
    menu.addAction(mActions[Reload]);

    menu.addSeparator();

    menu.addAction(mActions[ZoomIn]);
    menu.addAction(mActions[ZoomOut]);
    menu.addAction(mActions[ResetZoom]);

    menu.addAction(mActions[DocClose]);

    menu.exec(mWebView->mapToGlobal(pos));
}

QString HelpBrowser::symbolUnderCursor() {
    return mWebView->selectedText();
    // FIXME: should parse out word under cursor if no selection
}

bool HelpBrowser::openDocumentation() { return Main::openDocumentation(symbolUnderCursor()); }

void HelpBrowser::openDefinition() { return Main::openDefinition(symbolUnderCursor(), window()); }

void HelpBrowser::openCommandLine() { return Main::openCommandLine(symbolUnderCursor()); }

void HelpBrowser::findReferences() { return Main::findReferences(symbolUnderCursor(), window()); }

HelpBrowserFindBox::HelpBrowserFindBox(QWidget* parent): QLineEdit(parent) {
    setPlaceholderText(tr("Find in page..."));
    connect(this, SIGNAL(textChanged(QString)), this, SIGNAL(query(QString)));
}

bool HelpBrowserFindBox::event(QEvent* event) {
    switch (event->type()) {
    case QEvent::ShortcutOverride: {
        QKeyEvent* kevent = static_cast<QKeyEvent*>(event);
        if (kevent->key() == Qt::Key_Escape) {
            event->accept();
            return true;
        }
        if (kevent->key() == Qt::Key_W && (kevent->modifiers() & Qt::CTRL)) {
            MainWindow::instance()->helpBrowserDocklet()->close();
            event->accept();
            return true;
        }
        break;
    }
    case QEvent::KeyPress: {
        QKeyEvent* kevent = static_cast<QKeyEvent*>(event);
        switch (kevent->key()) {
        case Qt::Key_Return:
        case Qt::Key_Enter: {
            bool backwards = kevent->modifiers() & Qt::ShiftModifier;
            emit query(text(), backwards);
            return true;
        }
        case Qt::Key_Escape:
            clear();
        default:
            break;
        }
    }
    default:
        break;
    }

    return QLineEdit::event(event);
}

HelpBrowserDocklet::HelpBrowserDocklet(QWidget* parent): Docklet(tr("Help browser"), parent) {
    mHelpBrowser = new HelpBrowser;

    setAllowedAreas(Qt::AllDockWidgetAreas);
    setWidget(mHelpBrowser);

    mFindBox = new HelpBrowserFindBox();

    toolBar()->addWidget(mHelpBrowser->loadProgressIndicator(), 1);
    toolBar()->addAction(mHelpBrowser->mActions[HelpBrowser::GoHome]);
    toolBar()->addAction(mHelpBrowser->mActions[HelpBrowser::Back]);
    toolBar()->addAction(mHelpBrowser->mActions[HelpBrowser::Forward]);
    toolBar()->addAction(mHelpBrowser->mActions[HelpBrowser::Reload]);
    toolBar()->addWidget(mFindBox);

    connect(mFindBox, &HelpBrowserFindBox::query, mHelpBrowser, &HelpBrowser::findText);

    connect(Main::scProcess(), &ScProcess::started, this, &HelpBrowserDocklet::onInterpreterStart);

    OverridingAction* action;
    action = new OverridingAction(this);
    action->setShortcut(QKeySequence::Find);
    action->addToWidget(mHelpBrowser);
    action->addToWidget(toolBar());
    connect(action, &QAction::triggered, mFindBox, [=]() { mFindBox->setFocus(); });
    connect(action, &QAction::triggered, mFindBox, &HelpBrowserFindBox::selectAll);
}

} // namespace ScIDE

#endif // SC_USE_QTWEBENGINE
