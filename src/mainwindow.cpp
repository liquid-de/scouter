#include "mainwindow.h"

#include <QPainterPath>
#include "panels/previewpane.h"
#include "panels/terminalpanel.h"
#include "sidebar/rclonemanager.h"
#include "sidebar/sidebar.h"
#include "theme/theme.h"
#include "titlebar/chrome.h"
#include "titlebar/framelesshelper.h"
#include "titlebar/toolbararea.h"
#include "titlebar/windowbuttons.h"
#include "view/viewcontainer.h"

#include <KActionCollection>
#include <KConfigGroup>
#include <KFilePlacesModel>
#include <KIO/DropJob>
#include <KJobWidgets>
#include <KLocalizedString>
#include <KMessageWidget>
#include <KSharedConfig>
#include <KToolBar>
#include <KUrlNavigator>

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QMenu>
#include <QStandardPaths>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenuBar>
#include <QMouseEvent>
#include <QSlider>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>

// ---------------------------------------------------------------- TabPage

TabPage::TabPage(QWidget *parent)
    : QSplitter(Qt::Horizontal, parent)
{
    setObjectName(QStringLiteral("ScouterSplit"));
    setChildrenCollapsible(false);
    setHandleWidth(1);
}

ViewContainer *TabPage::active() const
{
    return m_active.data();
}

ViewContainer *TabPage::other() const
{
    for (ViewContainer *c : m_containers) {
        if (c != m_active) {
            return c;
        }
    }
    return nullptr;
}

void TabPage::setActive(ViewContainer *c)
{
    if (m_active == c) {
        return;
    }
    m_active = c;
    Q_EMIT activeChanged(c);
}

void TabPage::addContainer(ViewContainer *c)
{
    m_containers.append(c);
    addWidget(c);
    connect(c, &ViewContainer::activated, this, [this, c]() {
        setActive(c);
    });
    if (!m_active) {
        setActive(c);
    }
}

void TabPage::removeContainer(ViewContainer *c)
{
    m_containers.removeAll(c);
    if (m_active == c) {
        m_active = nullptr;
        setActive(m_containers.value(0));
    }
    c->hide();
    c->deleteLater();
}

// ---------------------------------------------------------------- MainWindow

MainWindow::MainWindow(const QList<Launch::Tab> &tabs, KFilePlacesModel *places)
    : KXmlGuiWindow(nullptr)
    , m_places(places)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_TranslucentBackground);
    setWindowFlag(Qt::FramelessWindowHint);
    setObjectName(QStringLiteral("ScouterMainWindow"));
    // Mouse side buttons (Back/Forward) navigate history anywhere in the window.
    qApp->installEventFilter(this);
    if (!m_places) {
        m_places = new KFilePlacesModel(this);
    }
    m_frameless = new FramelessHelper(this);

    buildUi();
    setupActions();
    setupToolbar();

    // Keys | Save | Create — no KToolBar (Finder's toolbar is our own) and no KStatusBar.
    setupGUI(QSize(1100, 700), Keys | Save | Create, QStringLiteral("scouterui.rc"));
    // The menubar exists for Plasma's global menu; it's only shown in-window when there
    // is no global menu and the user asked for it.
    const bool native = menuBar()->isNativeMenuBar();
    const KConfigGroup ui(KSharedConfig::openConfig(), QStringLiteral("UI"));
    menuBar()->setVisible(!native && ui.readEntry("ShowMenubar", false));
    // XMLGUI merges a default "mainToolBar" from ui_standards.rc; Finder's toolbar is ours.
    for (KToolBar *tb : toolBars()) {
        tb->hide();
        tb->toggleViewAction()->setEnabled(false);
        tb->toggleViewAction()->setVisible(false);
    }

    const QList<Launch::Tab> start = tabs.isEmpty() ? Launch::homePlan(homeUrl(), false, false) : tabs;
    for (const Launch::Tab &t : start) {
        openTabSpec(t, false);
    }
    m_tabBar->setCurrentIndex(0);
    onActiveContainerChanged();
    updateActions();
    // Paste follows the clipboard (copies made in other windows and apps too).
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &MainWindow::updateActions);
}

MainWindow::~MainWindow() = default;

QUrl MainWindow::homeUrl()
{
    const KConfigGroup g(KSharedConfig::openConfig(), QStringLiteral("General"));
    return QUrl::fromUserInput(g.readEntry("HomeUrl", QDir::homePath()), QDir::homePath(), QUrl::AssumeLocalFile);
}

MainWindow *MainWindow::openWindow(const QList<QUrl> &urls)
{
    Launch::Options o;
    o.urls = urls;
    return openWindow(Launch::plan(o));
}

MainWindow *MainWindow::openWindow(const QList<Launch::Tab> &tabs)
{
    auto *w = new MainWindow(tabs);
    w->show();
    return w;
}

void MainWindow::openTabSpec(const Launch::Tab &tab, bool activate)
{
    if (tab.panes.isEmpty()) {
        return;
    }
    const int index = openTab(tab.panes.first().folder, activate, activate ? -1 : m_tabStack->count());
    auto *page = qobject_cast<TabPage *>(m_tabStack->widget(index));
    if (!page) {
        return;
    }
    if (!tab.panes.first().select.isEmpty()) {
        page->active()->selectUrls(tab.panes.first().select);
    }
    if (tab.panes.size() > 1) {
        ViewContainer *first = page->active();
        ViewContainer *c = createContainer(tab.panes[1].folder);
        page->addContainer(c);
        page->setSizes({1, 1});
        if (!tab.panes[1].select.isEmpty()) {
            c->selectUrls(tab.panes[1].select);
        }
        page->setActive(first);
    }
    if (page == currentPage()) {
        updateActions();
    }
}

void MainWindow::removeAllTabs()
{
    while (m_tabStack->count() > 0) {
        QWidget *page = m_tabStack->widget(0);
        m_tabStack->removeWidget(page);
        m_tabBar->removeTab(0);
        page->deleteLater();
    }
}

QList<Launch::Tab> MainWindow::tabState(int *currentTab, QList<int> *activePanes) const
{
    QList<Launch::Tab> tabs;
    for (int i = 0; i < m_tabStack->count(); ++i) {
        auto *page = qobject_cast<TabPage *>(m_tabStack->widget(i));
        if (!page) {
            continue;
        }
        Launch::Tab t;
        int active = 0;
        const auto containers = page->containers();
        for (int k = 0; k < containers.size(); ++k) {
            t.panes.append({containers[k]->url(), {}});
            if (containers[k] == page->active()) {
                active = k;
            }
        }
        tabs.append(t);
        if (activePanes) {
            activePanes->append(active);
        }
    }
    if (currentTab) {
        *currentTab = m_tabBar->currentIndex();
    }
    return tabs;
}

void MainWindow::saveProperties(KConfigGroup &group)
{
    int current = 0;
    QList<int> active;
    const QList<Launch::Tab> tabs = tabState(&current, &active);
    group.writeEntry("TabCount", int(tabs.size()));
    group.writeEntry("CurrentTab", current);
    for (int i = 0; i < tabs.size(); ++i) {
        QStringList urls;
        for (const Launch::Pane &p : tabs[i].panes) {
            urls << p.folder.toString();
        }
        group.writeEntry(QStringLiteral("Tab%1Urls").arg(i), urls);
        group.writeEntry(QStringLiteral("Tab%1ActivePane").arg(i), active.value(i));
    }
}

void MainWindow::readProperties(const KConfigGroup &group)
{
    const int count = group.readEntry("TabCount", 0);
    QList<Launch::Tab> tabs;
    QList<int> active;
    for (int i = 0; i < count; ++i) {
        Launch::Tab t;
        const QStringList urls = group.readEntry(QStringLiteral("Tab%1Urls").arg(i), QStringList());
        for (const QString &u : urls.mid(0, 2)) {
            t.panes.append({QUrl(u), {}});
        }
        if (!t.panes.isEmpty()) {
            tabs.append(t);
            active.append(group.readEntry(QStringLiteral("Tab%1ActivePane").arg(i), 0));
        }
    }
    if (tabs.isEmpty()) {
        return; // keep the home tab the constructor opened
    }
    removeAllTabs();
    for (int i = 0; i < tabs.size(); ++i) {
        openTabSpec(tabs[i], false);
        auto *page = qobject_cast<TabPage *>(m_tabStack->widget(m_tabStack->count() - 1));
        if (page && active[i] == 1 && page->containers().size() > 1) {
            page->setActive(page->containers().at(1));
        }
    }
    const int current = std::clamp(group.readEntry("CurrentTab", 0), 0, int(tabs.size()) - 1);
    m_tabBar->setCurrentIndex(current);
    m_tabStack->setCurrentIndex(current);
    m_tabBar->setVisible(m_tabBar->count() > 1);
    updateToolbarInset();
    onActiveContainerChanged();
    updateActions();
}

void MainWindow::buildUi()
{
    m_root = new RootFrame(this);
    setCentralWidget(m_root);

    // Content (right side)
    m_content = new QWidget(m_root);
    m_content->setObjectName(QStringLiteral("ScouterContent"));
    m_content->setAttribute(Qt::WA_TranslucentBackground);
    auto *cl = new QVBoxLayout(m_content);
    cl->setContentsMargins(0, 0, 0, 0);
    cl->setSpacing(0);

    m_hsplit = new QSplitter(Qt::Horizontal, m_content);
    m_hsplit->setChildrenCollapsible(false);
    m_hsplit->setHandleWidth(1);
    m_vsplit = new QSplitter(Qt::Vertical, m_hsplit);
    m_vsplit->setChildrenCollapsible(false);
    m_vsplit->setHandleWidth(1);
    m_tabStack = new QStackedWidget(m_vsplit);
    m_terminal = new TerminalPanel(m_vsplit);
    m_terminal->hide();
    m_vsplit->addWidget(m_tabStack);
    m_vsplit->addWidget(m_terminal);
    m_vsplit->setStretchFactor(0, 3);
    m_vsplit->setStretchFactor(1, 1);
    m_infoPanel = new PreviewPane(PreviewPane::Style::Info, m_hsplit);
    m_infoPanel->setMinimumWidth(220);
    m_infoPanel->hide();
    m_hsplit->addWidget(m_vsplit);
    m_hsplit->addWidget(m_infoPanel);
    m_hsplit->setStretchFactor(0, 1);
    cl->addWidget(m_hsplit, 1);

    m_bottomBar = new BottomBar(m_places, m_content);
    cl->addWidget(m_bottomBar);

    // Toolbar overlays the top of the content so files scroll beneath the glass.
    m_toolbar = new ToolbarArea(m_content);
    m_toolbar->setMouseTracking(true);
    m_toolbar->setBackdropSource(m_hsplit);
    m_toolbar->raise();

    m_tabBar = new QTabBar(m_toolbar);
    m_tabBar->setObjectName(QStringLiteral("ScouterTabs"));
    m_tabBar->setDocumentMode(true);
    // Close buttons are added per tab in openTab(): the built-in one ignores the
    // pill margin/padding from the stylesheet and sits on the tab edge.
    m_tabBar->setTabsClosable(false);
    m_tabBar->setMovable(true);
    m_tabBar->setExpanding(true);
    m_tabBar->setElideMode(Qt::ElideMiddle);
    m_tabBar->setDrawBase(false);
    m_tabBar->setAcceptDrops(true);
    m_tabBar->hide();
    m_toolbar->setExtraBottom(m_tabBar);
    connect(m_toolbar, &ToolbarArea::heightChanged, this, &MainWindow::updateToolbarInset);

    connect(m_tabBar, &QTabBar::currentChanged, this, [this](int index) {
        if (index >= 0 && index < m_tabStack->count()) {
            m_tabStack->setCurrentIndex(index);
            onActiveContainerChanged();
        }
    });
    connect(m_tabBar, &QTabBar::tabCloseRequested, this, &MainWindow::closeTab);
    connect(m_tabBar, &QTabBar::tabMoved, this, [this](int from, int to) {
        QWidget *w = m_tabStack->widget(from);
        m_tabStack->removeWidget(w);
        m_tabStack->insertWidget(to, w);
        m_tabStack->setCurrentIndex(m_tabBar->currentIndex());
    });
    m_tabBar->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tabBar, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        const int idx = m_tabBar->tabAt(pos);
        if (idx < 0) {
            return;
        }
        QMenu menu(this);
        menu.addAction(QIcon::fromTheme(QStringLiteral("tab-duplicate")), i18n("Duplicate Tab"), this, [this, idx]() {
            auto *page = qobject_cast<TabPage *>(m_tabStack->widget(idx));
            openTab(page->active()->url());
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("window-new")), i18n("Move Tab to New Window"), this, [this, idx]() {
            auto *page = qobject_cast<TabPage *>(m_tabStack->widget(idx));
            const QUrl u = page->active()->url();
            openWindow({u});
            closeTab(idx);
        });
        menu.addSeparator();
        menu.addAction(QIcon::fromTheme(QStringLiteral("tab-close-other")), i18n("Close Other Tabs"), this, [this, idx]() {
            for (int i = m_tabBar->count() - 1; i >= 0; --i) {
                if (i != idx) {
                    closeTab(i);
                }
            }
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("tab-close")), i18n("Close Tab"), this, [this, idx]() {
            closeTab(idx);
        });
        menu.exec(m_tabBar->mapToGlobal(pos));
    });

    // Sidebar
    m_sidebarPanel = new SidebarPanel(m_root);
    auto *sl = new QVBoxLayout(m_sidebarPanel);
    sl->setContentsMargins(8, 52, 8, 12);
    m_sidebar = new Sidebar(m_places, m_sidebarPanel);
    sl->addWidget(m_sidebar);
    connect(m_sidebar, &Sidebar::urlRequested, this, &MainWindow::openUrl);
    connect(m_sidebar, &Sidebar::tabRequested, this, [this](const QUrl &u) {
        openTab(u);
    });
    connect(m_sidebar, &Sidebar::windowRequested, this, [](const QUrl &u) {
        openWindow({u});
    });
    connect(m_sidebar, &Sidebar::errorMessage, this, [this](const QString &msg) {
        if (ViewContainer *c = activeContainer()) {
            c->showError(msg);
        }
    });

    m_sidebarHandle = new SidebarHandle(m_root);
    connect(m_sidebarHandle, &SidebarHandle::dragged, this, [this](int gx) {
        if (m_dragStartX < 0) {
            m_dragStartX = gx;
            m_dragStartWidth = m_sidebarWidth;
        }
        m_sidebarWidth = std::clamp(m_dragStartWidth + gx - m_dragStartX, 150, 420);
        layoutChrome();
    });
    connect(m_sidebarHandle, &SidebarHandle::released, this, [this]() {
        m_dragStartX = -1;
        KConfigGroup g(KSharedConfig::openConfig(), QStringLiteral("UI"));
        g.writeEntry("SidebarWidth", m_sidebarWidth);
    });

    m_windowButtons = new WindowButtons(this, m_root);
    m_windowButtons->raise();

    const KConfigGroup ui(KSharedConfig::openConfig(), QStringLiteral("UI"));
    m_sidebarWidth = ui.readEntry("SidebarWidth", 220);
    m_sidebarVisible = ui.readEntry("ShowSidebar", true);

    connect(m_root, &RootFrame::resized, this, &MainWindow::layoutChrome);

    // Bottom bar wiring
    KUrlNavigator *nav = m_bottomBar->navigator();
    connect(nav, &KUrlNavigator::urlChanged, this, [this](const QUrl &u) {
        if (ViewContainer *c = activeContainer(); c && !c->url().matches(u, QUrl::StripTrailingSlash)) {
            c->setUrl(u);
        }
    });
    connect(nav, &KUrlNavigator::urlsDropped, this, [this](const QUrl &dest, QDropEvent *event) {
        KIO::DropJob *job = KIO::drop(event, dest);
        KJobWidgets::setWindow(job, this);
    });
    connect(nav, &KUrlNavigator::returnPressed, this, [this]() {
        m_bottomBar->navigator()->setUrlEditable(false);
        if (ViewContainer *c = activeContainer()) {
            c->focusView();
        }
    });
    m_bottomBar->setPathBarVisible(ui.readEntry("ShowPathBar", false));
    m_bottomBar->setStatusBarVisible(ui.readEntry("ShowStatusBar", true));
    QSlider *zoom = m_bottomBar->zoomSlider();
    zoom->setRange(0, ViewContainer::zoomLevels() - 1);
    connect(zoom, &QSlider::valueChanged, this, [this](int v) {
        if (ViewContainer *c = activeContainer(); c && c->zoomLevel() != v) {
            c->setZoomLevel(v);
        }
    });

    connect(m_toolbar, &ToolbarArea::searchRequested, this, &MainWindow::startSearch);
    connect(m_toolbar, &ToolbarArea::searchClosed, this, &MainWindow::endSearch);

    connect(Theme::self(), &Theme::changed, this, [this]() {
        qApp->setStyleSheet(Theme::self()->styleSheet());
        layoutChrome();
        update();
    });
    qApp->setStyleSheet(Theme::self()->styleSheet());

    connect(RcloneManager::self(), &RcloneManager::mountsChanged, this, [this]() {
        // A remote unmounted underneath an open view: go home instead of erroring.
        for (int i = 0; i < m_tabStack->count(); ++i) {
            auto *page = qobject_cast<TabPage *>(m_tabStack->widget(i));
            for (ViewContainer *c : page->containers()) {
                const QString path = c->url().toLocalFile();
                const QString mounts = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/scouter/mounts/");
                if (c->url().isLocalFile() && path.startsWith(mounts)) {
                    const QString remote = path.mid(mounts.size()).section(QLatin1Char('/'), 0, 0);
                    if (!RcloneManager::self()->isMounted(remote)) {
                        c->setUrl(QUrl::fromLocalFile(QDir::homePath()));
                    }
                }
            }
        }
    });
}

void MainWindow::layoutChrome()
{
    const int W = m_root->width();
    const int H = m_root->height();
    int contentX = 0;
    if (m_sidebarVisible) {
        // Full-height sidebar flush with the window's left edge (Finder style): the
        // window background is cut away there so the blurred desktop shows through.
        const QRect sb(0, 0, m_sidebarWidth + Theme::sidebarInset, H);
        m_sidebarPanel->setGeometry(sb);
        m_sidebarPanel->show();
        m_sidebarHandle->setGeometry(sb.right() - 3, sb.top() + 40, 8, sb.height() - 40);
        m_sidebarHandle->show();
        m_sidebarHandle->raise();
        m_root->setHole(sb, 0);
        contentX = sb.right() + 1;
        m_windowButtons->move(20, (Theme::toolbarHeight - m_windowButtons->sizeHint().height()) / 2);
        if (Theme::self()->translucentSidebar()) {
            // Blur only inside the window's rounded outline, or the square corners show.
            const qreal r = (isMaximized() || isFullScreen()) ? 0 : Theme::windowRadius;
            QPainterPath win;
            win.addRoundedRect(QRectF(0, 0, W, H), r, r);
            QPainterPath side;
            side.addRect(QRectF(sb));
            m_frameless->setBlurRegion(QRegion(win.intersected(side).toFillPolygon().toPolygon()));
        } else {
            m_frameless->setBlurRegion({});
        }
        m_toolbar->setLeadingSpace(0);
    } else {
        m_sidebarPanel->hide();
        m_sidebarHandle->hide();
        m_root->setHole({}, 0);
        m_windowButtons->move(20, (Theme::toolbarHeight - m_windowButtons->sizeHint().height()) / 2);
        m_frameless->setBlurRegion({});
        m_toolbar->setLeadingSpace(m_windowButtons->sizeHint().width() + 14);
    }
    m_windowButtons->resize(m_windowButtons->sizeHint());
    m_windowButtons->raise();
    m_content->setGeometry(contentX, 0, W - contentX, H);
    m_bottomBar->setRoundLeftCorner(!m_sidebarVisible);
    updateToolbarInset();
}

void MainWindow::updateToolbarInset()
{
    const int h = m_toolbar->preferredHeight();
    m_toolbar->setGeometry(0, 0, m_content->width(), h);
    m_toolbar->raise();
    for (int i = 0; i < m_tabStack->count(); ++i) {
        auto *page = qobject_cast<TabPage *>(m_tabStack->widget(i));
        for (ViewContainer *c : page->containers()) {
            c->setTopInset(h);
        }
    }
    m_infoPanel->setContentsMargins(0, h, 0, 0);
    m_toolbar->refreshBackdrop();
}

void MainWindow::showEvent(QShowEvent *e)
{
    KXmlGuiWindow::showEvent(e);
    layoutChrome();
    m_frameless->updateShadow();
}

void MainWindow::changeEvent(QEvent *e)
{
    KXmlGuiWindow::changeEvent(e);
    if (e->type() == QEvent::WindowStateChange) {
        layoutChrome();
        update();
    } else if (e->type() == QEvent::ActivationChange && isActiveWindow()) {
        RcloneManager::self()->refreshMounts();
    }
}

void MainWindow::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Escape) {
        if (ViewContainer *c = activeContainer(); c && c->filterBarVisible()) {
            c->showFilterBar(false);
            return;
        }
    }
    KXmlGuiWindow::keyPressEvent(e);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick) {
        auto *me = static_cast<QMouseEvent *>(event);
        const bool back = me->button() == Qt::BackButton;
        const bool forward = me->button() == Qt::ForwardButton;
        auto *w = qobject_cast<QWidget *>(watched);
        if ((back || forward) && w && w->window() == this) {
            // Prefer the pane under the cursor (split view), else the active one.
            ViewContainer *c = nullptr;
            for (QWidget *p = w; p && !c; p = p->parentWidget()) {
                c = qobject_cast<ViewContainer *>(p);
            }
            if (!c) {
                c = activeContainer();
            }
            if (c) {
                if (back && c->canGoBack()) {
                    c->goBack();
                } else if (forward && c->canGoForward()) {
                    c->goForward();
                }
            }
            return true;
        }
    }
    return KXmlGuiWindow::eventFilter(watched, event);
}

bool MainWindow::queryClose()
{
    KConfigGroup ui(KSharedConfig::openConfig(), QStringLiteral("UI"));
    ui.writeEntry("ShowSidebar", m_sidebarVisible);
    ui.writeEntry("SidebarWidth", m_sidebarWidth);
    ui.writeEntry("ShowPathBar", m_bottomBar->pathBarVisible());
    ui.writeEntry("ShowStatusBar", m_bottomBar->statusBarVisible());
    ui.sync();
    return true;
}

// ---------------------------------------------------------------- tabs & panes

ViewContainer *MainWindow::createContainer(const QUrl &url)
{
    auto *c = new ViewContainer(url);
    c->setTopInset(m_toolbar->preferredHeight());
    connectContainer(c);
    return c;
}

void MainWindow::connectContainer(ViewContainer *c)
{
    auto ifActive = [this, c](auto fn) {
        return [this, c, fn]() {
            if (c == activeContainer()) {
                fn();
            }
        };
    };
    connect(c, &ViewContainer::urlChanged, this, [this, c](const QUrl &) {
        // Tab titles follow the active pane of each tab.
        for (int i = 0; i < m_tabStack->count(); ++i) {
            auto *page = qobject_cast<TabPage *>(m_tabStack->widget(i));
            if (page->active() == c || page->containers().contains(c)) {
                const QUrl u = page->active() ? page->active()->url() : c->url();
                m_tabBar->setTabText(i, u.fileName().isEmpty() ? u.toDisplayString(QUrl::PreferLocalFile) : u.fileName());
                m_tabBar->setTabToolTip(i, u.toDisplayString(QUrl::PreferLocalFile));
            }
        }
        if (c == activeContainer()) {
            onActiveContainerChanged();
        }
    });
    connect(c, &ViewContainer::selectionChanged, this, ifActive([this]() {
        updateActions();
        if (m_infoPanel->isVisible()) {
            const KFileItemList sel = activeContainer()->selectedItems();
            m_infoPanel->setItems(sel.isEmpty() ? KFileItemList{activeContainer()->rootItem()} : sel);
        }
    }));
    connect(c, &ViewContainer::statusChanged, this, ifActive([this]() {
        updateStatus();
    }));
    connect(c, &ViewContainer::historyChanged, this, ifActive([this]() {
        updateHistoryActions();
    }));
    connect(c, &ViewContainer::viewPropsChanged, this, ifActive([this]() {
        updateViewActions();
        m_toolbar->refreshBackdrop();
    }));
    connect(c, &ViewContainer::contextMenuRequested, this, [this](const QPoint &pos, const KFileItemList &items) {
        if (items.isEmpty()) {
            showEmptyContextMenu(pos);
        } else {
            showItemContextMenu(pos, items);
        }
    });
    connect(c, &ViewContainer::tabRequested, this, [this](const QUrl &u) {
        openTab(u, false);
    });
}

TabPage *MainWindow::currentPage() const
{
    return qobject_cast<TabPage *>(m_tabStack->currentWidget());
}

ViewContainer *MainWindow::activeContainer() const
{
    TabPage *p = currentPage();
    return p ? p->active() : nullptr;
}

int MainWindow::openTab(const QUrl &url, bool activate, int at)
{
    auto *page = new TabPage(m_tabStack);
    ViewContainer *c = createContainer(url);
    page->addContainer(c);
    connect(page, &TabPage::activeChanged, this, [this, page]() {
        if (page == currentPage()) {
            onActiveContainerChanged();
        }
    });
    const int insertAt = at >= 0 ? std::min(at, int(m_tabBar->count())) : (m_tabBar->count() == 0 ? 0 : m_tabBar->currentIndex() + 1);
    m_tabStack->insertWidget(insertAt, page);
    const QString title = url.fileName().isEmpty() ? url.toDisplayString(QUrl::PreferLocalFile) : url.fileName();
    m_tabBar->insertTab(insertAt, title);
    auto *closeHolder = new QWidget(m_tabBar);
    auto *closeLayout = new QHBoxLayout(closeHolder);
    closeLayout->setContentsMargins(0, 0, 10, 0);
    auto *closeButton = new QToolButton(closeHolder);
    closeButton->setAutoRaise(true);
    closeButton->setFocusPolicy(Qt::NoFocus);
    closeButton->setIcon(QIcon::fromTheme(QStringLiteral("tab-close")));
    closeButton->setIconSize(QSize(12, 12));
    closeButton->setFixedSize(18, 18);
    closeButton->setToolTip(i18n("Close Tab"));
    closeLayout->addWidget(closeButton);
    connect(closeButton, &QToolButton::clicked, this, [this, closeHolder]() {
        for (int i = 0; i < m_tabBar->count(); ++i) {
            if (m_tabBar->tabButton(i, QTabBar::RightSide) == closeHolder) {
                closeTab(i);
                return;
            }
        }
    });
    m_tabBar->setTabButton(insertAt, QTabBar::RightSide, closeHolder);
    m_tabBar->setVisible(m_tabBar->count() > 1);
    if (activate) {
        m_tabBar->setCurrentIndex(insertAt);
    }
    updateToolbarInset();
    return insertAt;
}

void MainWindow::closeTab(int index)
{
    if (m_tabBar->count() <= 1) {
        close();
        return;
    }
    auto *page = qobject_cast<TabPage *>(m_tabStack->widget(index));
    if (page && page->active()) {
        m_closedTabs.prepend(page->active()->url());
        while (m_closedTabs.size() > 10) {
            m_closedTabs.removeLast();
        }
    }
    m_tabBar->removeTab(index);
    m_tabStack->removeWidget(page);
    page->deleteLater();
    m_tabBar->setVisible(m_tabBar->count() > 1);
    m_tabStack->setCurrentIndex(m_tabBar->currentIndex());
    updateToolbarInset();
    onActiveContainerChanged();
    updateActions();
}

void MainWindow::openUrl(const QUrl &url)
{
    if (ViewContainer *c = activeContainer()) {
        c->setUrl(url);
        c->focusView();
    } else {
        openTab(url);
    }
}

void MainWindow::selectInNewTab(const QUrl &fileUrl)
{
    const QUrl dir = fileUrl.adjusted(QUrl::RemoveFilename);
    openTab(dir);
    if (ViewContainer *c = activeContainer()) {
        c->selectUrls({fileUrl});
    }
}

void MainWindow::toggleSplit()
{
    TabPage *page = currentPage();
    if (!page) {
        return;
    }
    if (page->containers().size() > 1) {
        // Close the inactive pane, like Dolphin.
        page->removeContainer(page->other());
    } else {
        ViewContainer *c = createContainer(page->active()->url());
        page->addContainer(c);
        page->setSizes({1, 1});
        c->setTopInset(m_toolbar->preferredHeight());
        page->setActive(c);
        c->focusView();
    }
    updateActions();
    m_toolbar->refreshBackdrop();
}

void MainWindow::splitToTabs()
{
    // Dolphin's "Split View to Tabs": the other pane becomes its own tab next to this one.
    TabPage *page = currentPage();
    if (!page || page->containers().size() < 2) {
        return;
    }
    ViewContainer *other = page->other();
    const QUrl url = other->url();
    page->removeContainer(other);
    openTab(url, false, m_tabBar->currentIndex() + 1);
    updateActions();
    m_toolbar->refreshBackdrop();
}

void MainWindow::popOut()
{
    TabPage *page = currentPage();
    if (!page || page->containers().size() < 2) {
        return;
    }
    ViewContainer *c = page->active();
    openWindow({c->url()});
    page->removeContainer(c);
    updateActions();
}

void MainWindow::onActiveContainerChanged()
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    updateTitle();
    updateStatus();
    updateHistoryActions();
    updateViewActions();
    updateActions();
    m_sidebar->setCurrentUrl(c->url());
    {
        const QSignalBlocker block(m_bottomBar->navigator());
        m_bottomBar->navigator()->setLocationUrl(c->url());
    }
    m_terminal->setUrl(c->url());
    if (m_infoPanel->isVisible()) {
        const KFileItemList sel = c->selectedItems();
        m_infoPanel->setItems(sel.isEmpty() ? KFileItemList{c->rootItem()} : sel);
    }
    m_toolbar->refreshBackdrop();
}

void MainWindow::updateTitle()
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    const QUrl u = c->url();
    QString name = u.fileName();
    if (u.scheme() == QLatin1String("recentlyused")) {
        name = i18n("Recents"); // not "files" (recentlyused:/files)
    } else if (name.isEmpty()) {
        if (u.isLocalFile() && u.toLocalFile() == QLatin1String("/")) {
            name = i18n("Root");
        } else if (u.scheme() == QLatin1String("trash")) {
            name = i18n("Trash");
        } else {
            name = u.toDisplayString(QUrl::PreferLocalFile);
        }
    }
    if (u.isLocalFile() && QDir(u.toLocalFile()) == QDir::home()) {
        name = QDir::home().dirName();
    }
    if (u.scheme() == QLatin1String("baloosearch") || u.scheme() == QLatin1String("filenamesearch")) {
        name = i18n("Searching “%1”", m_toolbar->searchField()->text());
    }
    m_toolbar->setTitle(name, c->locationSuffix());
    setWindowTitle(name);
}

void MainWindow::updateStatus()
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    m_bottomBar->setStatus(c->statusText());
    const QSignalBlocker block(m_bottomBar->zoomSlider());
    m_bottomBar->zoomSlider()->setValue(c->zoomLevel());
}

void MainWindow::setSidebarVisible(bool visible)
{
    m_sidebarVisible = visible;
    layoutChrome();
    if (QAction *a = actionCollection()->action(QStringLiteral("show_sidebar"))) {
        a->setChecked(visible);
    }
}

void MainWindow::setInfoPanelVisible(bool visible)
{
    m_infoPanel->setVisible(visible);
    if (visible && activeContainer()) {
        const KFileItemList sel = activeContainer()->selectedItems();
        m_infoPanel->setItems(sel.isEmpty() ? KFileItemList{activeContainer()->rootItem()} : sel);
    }
    m_toolbar->refreshBackdrop();
}

void MainWindow::setTerminalVisible(bool visible)
{
    m_terminal->setVisible(visible);
    if (visible) {
        if (ViewContainer *c = activeContainer()) {
            m_terminal->setUrl(c->url());
        }
        m_terminal->setFocus();
    } else if (ViewContainer *c = activeContainer()) {
        c->focusView();
    }
}
