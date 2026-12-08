// Actions, menus (global menu via XMLGUI), context menus and file operations.

#include "mainwindow.h"
#include "dbus/filemanager1.h"
#include "ops/tags.h"
#include "panels/previewpane.h"
#include "panels/terminalpanel.h"
#include "settings/settingsdialog.h"
#include "sidebar/rclonemanager.h"
#include "sidebar/sidebar.h"
#include "theme/theme.h"
#include "titlebar/chrome.h"
#include "titlebar/toolbararea.h"
#include "view/viewcontainer.h"

#include <Baloo/IndexerConfig>
#include <Baloo/Query>
#include <KActionCollection>
#include <KActionMenu>
#include <KBookmarkManager>
#include <KBookmarkMenu>
#include <KBookmarkOwner>
#include <KColorSchemeManager>
#include <KColorSchemeMenu>
#include <KConfigGroup>
#include <KDirLister>
#include <KDirModel>
#include <KUrlComboBox>
#include <KFileItemActions>
#include <KFileItemListProperties>
#include <KFilePlacesModel>
#include <KFileUtils>
#include <KIO/CommandLauncherJob>
#include <KIO/CopyJob>
#include <KIO/DeleteOrTrashJob>
#include <KIO/FileUndoManager>
#include <KIO/JobUiDelegateFactory>
#include <KIO/MkdirJob>
#include <KIO/OpenFileManagerWindowJob>
#include <KIO/Paste>
#include <KIO/PasteJob>
#include <KIO/RestoreJob>
#include <KIO/SimpleJob>
#include <KJobUiDelegate>
#include <KJobWidgets>
#include <KLocalizedString>
#include <KMessageBox>
#include <KNewFileMenu>
#include <KPropertiesDialog>
#include <KProtocolInfo>
#include <KSharedConfig>
#include <KStandardAction>
#include <KTerminalLauncherJob>
#include <KToggleAction>
#include <KUrlMimeData>
#include <KUrlNavigator>

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDir>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QMimeDatabase>
#include <QPainter>
#include <QProcess>
#include <QStandardPaths>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QWidgetAction>

// ---------------------------------------------------------------- bookmarks

class BookmarkOwner : public KBookmarkOwner
{
public:
    explicit BookmarkOwner(MainWindow *w)
        : m_window(w)
    {
    }
    QUrl currentUrl() const override
    {
        return m_window->activeContainer() ? m_window->activeContainer()->url() : QUrl();
    }
    QString currentTitle() const override
    {
        const QUrl u = currentUrl();
        return u.fileName().isEmpty() ? u.toDisplayString(QUrl::PreferLocalFile) : u.fileName();
    }
    QString currentIcon() const override
    {
        return KIO::iconNameForUrl(currentUrl());
    }
    bool supportsTabs() const override
    {
        return true;
    }
    void openBookmark(const KBookmark &bm, Qt::MouseButtons mb, Qt::KeyboardModifiers km) override
    {
        if (mb & Qt::MiddleButton || km & Qt::ControlModifier) {
            m_window->openTab(bm.url());
        } else {
            m_window->openUrl(bm.url());
        }
    }
    void openFolderinTabs(const KBookmarkGroup &group) override
    {
        for (KBookmark bm = group.first(); !bm.isNull(); bm = group.next(bm)) {
            if (!bm.isGroup() && !bm.isSeparator()) {
                m_window->openTab(bm.url(), false);
            }
        }
    }

private:
    MainWindow *m_window;
};

// ---------------------------------------------------------------- helpers

QAction *MainWindow::addAction(const QString &name, const QString &text, const QString &icon, const QKeySequence &shortcut, std::function<void()> slot)
{
    QAction *a = actionCollection()->addAction(name);
    a->setText(text);
    if (!icon.isEmpty()) {
        a->setIcon(QIcon::fromTheme(icon));
    }
    if (!shortcut.isEmpty()) {
        actionCollection()->setDefaultShortcut(a, shortcut);
    }
    if (slot) {
        connect(a, &QAction::triggered, this, [slot]() {
            slot();
        });
    }
    return a;
}

QList<QUrl> MainWindow::selectedUrls() const
{
    QList<QUrl> urls;
    if (ViewContainer *c = activeContainer()) {
        for (const KFileItem &it : c->selectedItems()) {
            urls.append(it.url());
        }
    }
    return urls;
}

// ---------------------------------------------------------------- setupActions

void MainWindow::setupActions()
{
    KActionCollection *ac = actionCollection();
    auto container = [this]() {
        return activeContainer();
    };

    // ---- File
    addAction(QStringLiteral("open_items"), i18n("Open"), QStringLiteral("document-open"), QKeySequence(Qt::CTRL | Qt::Key_O), [this]() {
        if (ViewContainer *c = activeContainer()) {
            c->openItems(c->selectedItems());
        }
    });
    addAction(QStringLiteral("new_window"), i18n("New Window"), QStringLiteral("window-new"), QKeySequence(Qt::CTRL | Qt::Key_N), [this]() {
        openWindow({activeContainer() ? activeContainer()->url() : QUrl::fromLocalFile(QDir::homePath())});
    });
    addAction(QStringLiteral("new_tab"), i18n("New Tab"), QStringLiteral("tab-new"), QKeySequence(Qt::CTRL | Qt::Key_T), [this]() {
        openTab(activeContainer() ? activeContainer()->url() : QUrl::fromLocalFile(QDir::homePath()));
    });
    addAction(QStringLiteral("undo_close_tab"), i18n("Undo Close Tab"), QStringLiteral("edit-undo"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T), [this]() {
        if (!m_closedTabs.isEmpty()) {
            openTab(m_closedTabs.takeFirst());
        }
    });
    addAction(QStringLiteral("new_folder"), i18n("New Folder"), QStringLiteral("folder-new"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N), [this]() {
        newFolder();
    });
    addAction(QStringLiteral("new_folder_with_selection"), i18n("New Folder with Selection"), QStringLiteral("folder-new"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_N), [this]() {
        newFolderWithSelection();
    });

    m_newFileMenu = new KNewFileMenu(this);
    m_newFileMenu->setText(i18n("Create New"));
    m_newFileMenu->setIcon(QIcon::fromTheme(QStringLiteral("document-new")));
    m_newFileMenu->setPopupMode(QToolButton::InstantPopup);
    m_newFileMenu->setSelectDirWhenAlreadyExist(true);
    ac->addAction(QStringLiteral("create_new"), m_newFileMenu);
    connect(m_newFileMenu->menu(), &QMenu::aboutToShow, this, [this]() {
        if (ViewContainer *c = activeContainer()) {
            m_newFileMenu->setWorkingDirectory(c->url());
        }
        m_newFileMenu->checkUpToDate();
    });
    connect(m_newFileMenu, &KNewFileMenu::fileCreated, this, [this](const QUrl &u) {
        if (ViewContainer *c = activeContainer()) {
            c->selectUrls({u});
        }
    });
    connect(m_newFileMenu, &KNewFileMenu::directoryCreated, this, [this](const QUrl &u) {
        if (ViewContainer *c = activeContainer()) {
            c->selectUrls({u});
        }
    });

    addAction(QStringLiteral("add_to_places"), i18n("Add to Sidebar"), QStringLiteral("bookmark-new"), {}, [this]() {
        addToPlaces();
    });
    addAction(QStringLiteral("rename"), i18n("Rename…"), QStringLiteral("edit-rename"), QKeySequence(Qt::Key_F2), [this]() {
        if (ViewContainer *c = activeContainer()) {
            c->renameSelected();
        }
    });
    addAction(QStringLiteral("duplicate"), i18n("Duplicate Here"), QStringLiteral("edit-copy"), QKeySequence(Qt::CTRL | Qt::Key_D), [this]() {
        duplicate();
    });
    addAction(QStringLiteral("compress_zip"), i18n("Compress to ZIP"), QStringLiteral("archive-insert"), {}, [this]() {
        compressSelection();
    });
    addAction(QStringLiteral("extract_here"), i18n("Extract Here"), QStringLiteral("archive-extract"), {}, [this]() {
        extractSelection();
    });
    addAction(QStringLiteral("move_to_trash"), i18n("Move to Trash"), QStringLiteral("user-trash"), QKeySequence(Qt::Key_Delete), [this]() {
        trashOrDelete(false);
    });
    addAction(QStringLiteral("delete"), i18n("Delete…"), QStringLiteral("edit-delete"), QKeySequence(Qt::SHIFT | Qt::Key_Delete), [this]() {
        trashOrDelete(true);
    });
    addAction(QStringLiteral("restore_from_trash"), i18n("Put Back"), QStringLiteral("edit-undo"), {}, [this]() {
        restoreFromTrash();
    });
    addAction(QStringLiteral("empty_trash"), i18n("Empty Trash…"), QStringLiteral("trash-empty"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Delete), [this]() {
        auto *job = new KIO::DeleteOrTrashJob({QUrl(QStringLiteral("trash:/"))}, KIO::AskUserActionInterface::EmptyTrash,
                                              KIO::AskUserActionInterface::DefaultConfirmation, this);
        KJobWidgets::setWindow(job, this);
        job->start();
    });
    addAction(QStringLiteral("show_target"), i18n("Show Original"), QStringLiteral("go-jump"), QKeySequence(Qt::CTRL | Qt::Key_R), [this]() {
        showTarget();
    });
    {
        QAction *props = addAction(QStringLiteral("properties"), i18n("Properties"), QStringLiteral("document-properties"), QKeySequence(Qt::ALT | Qt::Key_Return), [this]() {
            showProperties();
        });
        ac->setDefaultShortcuts(props, {QKeySequence(Qt::ALT | Qt::Key_Return), QKeySequence(Qt::ALT | Qt::Key_Enter)});
    }
    {
        QAction *closeTabAction = addAction(QStringLiteral("close_tab"), i18n("Close Tab"), QStringLiteral("tab-close"), QKeySequence(Qt::CTRL | Qt::Key_W), [this]() {
            closeTab(m_tabBar->currentIndex());
        });
        ac->setDefaultShortcuts(closeTabAction, {QKeySequence(Qt::CTRL | Qt::Key_W), QKeySequence(Qt::CTRL | Qt::Key_Escape)});
    }

    // Tab switching (Dolphin's keys; Ctrl+[ / Ctrl+] stay Back/Forward as in Finder).
    auto switchTab = [this](int delta) {
        const int n = m_tabBar->count();
        if (n > 1) {
            m_tabBar->setCurrentIndex((m_tabBar->currentIndex() + delta + n) % n);
        }
    };
    {
        QAction *next = addAction(QStringLiteral("activate_next_tab"), i18n("Go to Next Tab"), QStringLiteral("go-next-view"), {}, [switchTab]() {
            switchTab(1);
        });
        ac->setDefaultShortcuts(next, {QKeySequence(Qt::CTRL | Qt::Key_Tab), QKeySequence(Qt::CTRL | Qt::Key_PageDown)});
        QAction *prev = addAction(QStringLiteral("activate_prev_tab"), i18n("Go to Previous Tab"), QStringLiteral("go-previous-view"), {}, [switchTab]() {
            switchTab(-1);
        });
        ac->setDefaultShortcuts(prev, {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), QKeySequence(Qt::CTRL | Qt::Key_PageUp)});
    }
    for (int i = 0; i < 9; ++i) {
        addAction(QStringLiteral("activate_tab_%1").arg(i), i18n("Go to Tab %1", i + 1), {}, QKeySequence(Qt::ALT | (Qt::Key_1 + i)), [this, i]() {
            if (i < m_tabBar->count()) {
                m_tabBar->setCurrentIndex(i);
            }
        });
    }
    addAction(QStringLiteral("activate_last_tab"), i18n("Go to Last Tab"), {}, QKeySequence(Qt::ALT | Qt::Key_0), [this]() {
        m_tabBar->setCurrentIndex(m_tabBar->count() - 1);
    });
    KStandardAction::quit(qApp, &QApplication::closeAllWindows, ac);

    // ---- Edit
    QAction *undo = KStandardAction::undo(KIO::FileUndoManager::self(), &KIO::FileUndoManager::undo, ac);
    undo->setEnabled(KIO::FileUndoManager::self()->isUndoAvailable());
    connect(KIO::FileUndoManager::self(), &KIO::FileUndoManager::undoAvailable, undo, &QAction::setEnabled);
    connect(KIO::FileUndoManager::self(), &KIO::FileUndoManager::undoTextChanged, undo, &QAction::setText);
    KIO::FileUndoManager::self()->uiInterface()->setParentWidget(this);

    QAction *cutAction = KStandardAction::cut(this, [this]() { copySelection(true); }, ac);
    ac->setDefaultShortcut(cutAction, QKeySequence(Qt::CTRL | Qt::Key_X));
    KStandardAction::copy(this, [this]() { copySelection(false); }, ac);
    KStandardAction::paste(this, &MainWindow::paste, ac);
    addAction(QStringLiteral("copy_location"), i18n("Copy Location"), QStringLiteral("edit-copy-path"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C), [this]() {
        copyLocation();
    });
    {
        QAction *filter = addAction(QStringLiteral("show_filter_bar"), i18n("Filter…"), QStringLiteral("view-filter"), QKeySequence(Qt::CTRL | Qt::Key_I), [this]() {
            if (ViewContainer *c = activeContainer()) {
                c->showFilterBar(!c->filterBarVisible());
            }
        });
        // "/" is only a shortcut when no text field has focus (line edits take it first).
        ac->setDefaultShortcuts(filter, {QKeySequence(Qt::CTRL | Qt::Key_I), QKeySequence(Qt::Key_Slash)});
    }
    addAction(QStringLiteral("search"), i18n("Search…"), QStringLiteral("edit-find"), QKeySequence(Qt::CTRL | Qt::Key_F), [this]() {
        m_toolbar->showSearch(true);
    });
    KToggleAction *selMode = new KToggleAction(QIcon::fromTheme(QStringLiteral("checkbox")), i18n("Select Files and Folders"), ac);
    ac->addAction(QStringLiteral("toggle_selection_mode"), selMode);
    connect(selMode, &QAction::toggled, this, [this](bool on) {
        if (ViewContainer *c = activeContainer()) {
            c->setSelectionModeEnabled(on);
        }
    });
    addAction(QStringLiteral("copy_to_inactive_split_view"), i18n("Copy to Other View"), QStringLiteral("edit-copy"), QKeySequence(Qt::SHIFT | Qt::Key_F5), [this]() {
        copyOrMoveToOtherView(false);
    });
    addAction(QStringLiteral("move_to_inactive_split_view"), i18n("Move to Other View"), QStringLiteral("edit-cut"), QKeySequence(Qt::SHIFT | Qt::Key_F6), [this]() {
        copyOrMoveToOtherView(true);
    });
    KStandardAction::selectAll(this, [this]() { if (ViewContainer *c = activeContainer()) c->selectAll(); }, ac);
    addAction(QStringLiteral("invert_selection"), i18n("Invert Selection"), QStringLiteral("edit-select-invert"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_A), [this]() {
        if (ViewContainer *c = activeContainer()) {
            c->invertSelection();
        }
    });
    addAction(QStringLiteral("quick_look"), i18n("Quick Look"), QStringLiteral("view-preview"), QKeySequence(Qt::Key_Space), [this]() {
        quickLook();
    });

    // ---- View
    KStandardAction::redisplay(this, [this]() { if (ViewContainer *c = activeContainer()) c->reload(); }, ac);
    KStandardAction::zoomIn(this, [this]() { if (ViewContainer *c = activeContainer()) c->zoomIn(); }, ac);
    KStandardAction::zoomOut(this, [this]() { if (ViewContainer *c = activeContainer()) c->zoomOut(); }, ac);
    addAction(QStringLiteral("view_zoom_reset"), i18n("Reset Zoom Level"), QStringLiteral("zoom-original"), QKeySequence(Qt::CTRL | Qt::Key_0), [this]() {
        if (ViewContainer *c = activeContainer()) {
            c->resetZoom();
        }
    });

    // View mode
    m_viewModeGroup = new QActionGroup(this);
    struct ModeDef {
        const char *name;
        QString text;
        const char *icon;
        int key;
        ViewContainer::Mode mode;
    };
    const ModeDef modes[] = {
        {"view_icons", i18n("as Icons"), "view-list-icons", Qt::Key_1, ViewContainer::Mode::Icons},
        {"view_list", i18n("as List"), "view-list-details", Qt::Key_2, ViewContainer::Mode::List},
        {"view_columns", i18n("as Columns"), "view-file-columns", Qt::Key_3, ViewContainer::Mode::Columns},
        {"view_gallery", i18n("as Gallery"), "view-preview", Qt::Key_4, ViewContainer::Mode::Gallery},
    };
    auto *modeMenu = new KActionMenu(QIcon::fromTheme(QStringLiteral("view-choose")), i18n("Change View Mode"), this);
    ac->addAction(QStringLiteral("view_mode_menu"), modeMenu);
    for (const ModeDef &m : modes) {
        QAction *a = addAction(QString::fromLatin1(m.name), m.text, QString::fromLatin1(m.icon), QKeySequence(Qt::CTRL | m.key), nullptr);
        a->setCheckable(true);
        a->setActionGroup(m_viewModeGroup);
        a->setData(int(m.mode));
        const ViewContainer::Mode mode = m.mode;
        connect(a, &QAction::triggered, this, [this, mode]() {
            if (ViewContainer *c = activeContainer()) {
                c->setMode(mode);
            }
        });
        modeMenu->addAction(a);
    }

    // Sort by
    m_sortGroup = new QActionGroup(this);
    auto *sortMenu = new KActionMenu(QIcon::fromTheme(QStringLiteral("view-sort")), i18n("Sort By"), this);
    sortMenu->setPopupMode(QToolButton::InstantPopup);
    ac->addAction(QStringLiteral("sort_menu"), sortMenu);
    const QList<QPair<QString, int>> sorts = {
        {i18n("Name"), KDirModel::Name},
        {i18n("Kind"), KDirModel::Type},
        {i18n("Date Modified"), KDirModel::ModifiedTime},
        {i18n("Size"), KDirModel::Size},
        {i18n("Owner"), KDirModel::Owner},
        {i18n("Permissions"), KDirModel::Permissions},
    };
    for (const auto &s : sorts) {
        QAction *a = sortMenu->menu()->addAction(s.first);
        a->setCheckable(true);
        a->setData(s.second);
        a->setActionGroup(m_sortGroup);
        const int col = s.second;
        connect(a, &QAction::triggered, this, [this, col]() {
            if (ViewContainer *c = activeContainer()) {
                c->setSort(col, c->sortOrder());
            }
        });
    }
    sortMenu->menu()->addSeparator();
    QAction *desc = sortMenu->menu()->addAction(i18n("Descending"));
    desc->setObjectName(QStringLiteral("sort_descending"));
    desc->setCheckable(true);
    connect(desc, &QAction::triggered, this, [this](bool on) {
        if (ViewContainer *c = activeContainer()) {
            c->setSort(c->sortColumn(), on ? Qt::DescendingOrder : Qt::AscendingOrder);
        }
    });
    QAction *foldersFirst = sortMenu->menu()->addAction(i18n("Folders First"));
    foldersFirst->setObjectName(QStringLiteral("sort_folders_first"));
    foldersFirst->setCheckable(true);
    connect(foldersFirst, &QAction::triggered, this, [this](bool on) {
        if (ViewContainer *c = activeContainer()) {
            c->setFoldersFirst(on);
        }
    });

    // Group by
    m_groupGroup = new QActionGroup(this);
    auto *groupMenu = new KActionMenu(QIcon::fromTheme(QStringLiteral("view-group")), i18n("Group By"), this);
    groupMenu->setPopupMode(QToolButton::InstantPopup);
    ac->addAction(QStringLiteral("group_menu"), groupMenu);
    const QList<QPair<QString, SortFilterProxy::GroupBy>> groups = {
        {i18n("None"), SortFilterProxy::GroupBy::None},
        {i18n("Kind"), SortFilterProxy::GroupBy::Kind},
        {i18n("Date Modified"), SortFilterProxy::GroupBy::DateModified},
        {i18n("Size"), SortFilterProxy::GroupBy::Size},
        {i18n("Name"), SortFilterProxy::GroupBy::Name},
        {i18n("Tags"), SortFilterProxy::GroupBy::Tags},
    };
    for (const auto &g : groups) {
        QAction *a = groupMenu->menu()->addAction(g.first);
        a->setCheckable(true);
        a->setData(int(g.second));
        a->setActionGroup(m_groupGroup);
        const auto gb = g.second;
        connect(a, &QAction::triggered, this, [this, gb]() {
            if (ViewContainer *c = activeContainer()) {
                c->setGroupBy(gb);
            }
        });
        if (g.second == SortFilterProxy::GroupBy::None) {
            groupMenu->menu()->addSeparator();
        }
    }

    // Additional information (list view columns)
    auto *infoMenu = new KActionMenu(QIcon::fromTheme(QStringLiteral("documentinfo")), i18n("Show Additional Information"), this);
    ac->addAction(QStringLiteral("additional_info"), infoMenu);
    const QList<QPair<QString, int>> columns = {
        {i18n("Date Modified"), KDirModel::ModifiedTime},
        {i18n("Size"), KDirModel::Size},
        {i18n("Kind"), KDirModel::Type},
        {i18n("Permissions"), KDirModel::Permissions},
        {i18n("Owner"), KDirModel::Owner},
        {i18n("Group"), KDirModel::Group},
    };
    connect(infoMenu->menu(), &QMenu::aboutToShow, this, [this, infoMenu]() {
        ViewContainer *c = activeContainer();
        for (QAction *a : infoMenu->menu()->actions()) {
            a->setChecked(c && c->isColumnVisible(a->data().toInt()));
        }
    });
    for (const auto &col : columns) {
        QAction *a = infoMenu->menu()->addAction(col.first);
        a->setCheckable(true);
        a->setData(col.second);
        const int column = col.second;
        connect(a, &QAction::triggered, this, [this, column](bool on) {
            for (int i = 0; i < m_tabStack->count(); ++i) {
                for (ViewContainer *c : qobject_cast<TabPage *>(m_tabStack->widget(i))->containers()) {
                    c->setColumnVisible(column, on);
                }
            }
        });
    }

    auto *previews = new KToggleAction(QIcon::fromTheme(QStringLiteral("view-preview")), i18n("Show Previews"), ac);
    ac->addAction(QStringLiteral("show_preview"), previews);
    ac->setDefaultShortcut(previews, QKeySequence(Qt::Key_F12));
    connect(previews, &QAction::triggered, this, [this](bool on) {
        if (ViewContainer *c = activeContainer()) {
            c->setShowPreviews(on);
        }
    });
    auto *hidden = new KToggleAction(QIcon::fromTheme(QStringLiteral("view-visible")), i18n("Show Hidden Files"), ac);
    ac->addAction(QStringLiteral("show_hidden_files"), hidden);
    ac->setDefaultShortcuts(hidden, {QKeySequence(Qt::CTRL | Qt::Key_H), QKeySequence(Qt::ALT | Qt::Key_Period), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Period)});
    connect(hidden, &QAction::triggered, this, [this](bool on) {
        if (ViewContainer *c = activeContainer()) {
            c->setShowHidden(on);
        }
    });
    auto *admin = new KToggleAction(QIcon::fromTheme(QStringLiteral("system-users")), i18n("Act as Administrator"), ac);
    ac->addAction(QStringLiteral("act_as_admin"), admin);
    ac->setDefaultShortcut(admin, QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_A));
    admin->setEnabled(KProtocolInfo::isKnownProtocol(QStringLiteral("admin")));
    connect(admin, &QAction::triggered, this, &MainWindow::toggleAdmin);
    addAction(QStringLiteral("view_properties_reset"), i18n("Restore View to Defaults"), QStringLiteral("edit-reset"), {}, [this]() {
        if (ViewContainer *c = activeContainer()) {
            c->resetViewProps();
        }
    });
    addAction(QStringLiteral("split_view"), i18n("Split"), QStringLiteral("view-split-left-right"), QKeySequence(Qt::Key_F3), [this]() {
        toggleSplit();
    });
    addAction(QStringLiteral("popout_split_view"), i18n("Pop Out"), QStringLiteral("window-new"), QKeySequence(Qt::SHIFT | Qt::Key_F3), [this]() {
        popOut();
    });
    addAction(QStringLiteral("move_to_tabs_split_view"), i18n("Split View to Tabs"), QStringLiteral("tab-new"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F3), [this]() {
        splitToTabs();
    });
    addAction(QStringLiteral("focus_other_view"), i18n("Focus Other View"), QStringLiteral("view-split-left-right"), QKeySequence(Qt::CTRL | Qt::Key_F3), [this]() {
        if (TabPage *p = currentPage(); p && p->other()) {
            ViewContainer *o = p->other();
            p->setActive(o);
            o->focusView();
        }
    });
    addAction(QStringLiteral("stop"), i18n("Stop"), QStringLiteral("process-stop"), QKeySequence(Qt::Key_Escape), [this]() {
        if (ViewContainer *c = activeContainer()) {
            c->stopLoading();
        }
    })->setShortcutContext(Qt::WidgetShortcut);

    auto *sidebarAction = new KToggleAction(QIcon::fromTheme(QStringLiteral("sidebar-show")), i18n("Sidebar"), ac);
    ac->addAction(QStringLiteral("show_sidebar"), sidebarAction);
    ac->setDefaultShortcuts(sidebarAction, {QKeySequence(Qt::Key_F9), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_S)});
    sidebarAction->setChecked(m_sidebarVisible);
    connect(sidebarAction, &QAction::toggled, this, &MainWindow::setSidebarVisible);
    auto *infoAction = new KToggleAction(QIcon::fromTheme(QStringLiteral("documentinfo")), i18n("Information"), ac);
    ac->addAction(QStringLiteral("show_info_panel"), infoAction);
    ac->setDefaultShortcuts(infoAction, {QKeySequence(Qt::Key_F11), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P)});
    connect(infoAction, &QAction::toggled, this, &MainWindow::setInfoPanelVisible);
    auto *termAction = new KToggleAction(QIcon::fromTheme(QStringLiteral("utilities-terminal")), i18n("Terminal"), ac);
    ac->addAction(QStringLiteral("show_terminal_panel"), termAction);
    ac->setDefaultShortcut(termAction, QKeySequence(Qt::Key_F4));
    connect(termAction, &QAction::toggled, this, &MainWindow::setTerminalVisible);
    addAction(QStringLiteral("focus_terminal_panel"), i18n("Focus Terminal Panel"), QStringLiteral("utilities-terminal"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F4), [this, termAction]() {
        // Like Dolphin: toggles keyboard focus between the shell and the file view.
        if (m_terminal->isVisible() && m_terminal->terminalHasFocus()) {
            if (ViewContainer *c = activeContainer()) {
                c->focusView();
            }
            return;
        }
        if (!termAction->isChecked()) {
            termAction->setChecked(true);
        }
        m_terminal->focusTerminal();
    });
    addAction(QStringLiteral("focus_places_panel"), i18n("Focus Places Panel"), QStringLiteral("compass"), QKeySequence(Qt::CTRL | Qt::Key_P), [this]() {
        if (m_sidebar->hasFocus()) {
            if (ViewContainer *c = activeContainer()) {
                c->focusView();
            }
            return;
        }
        if (!m_sidebarVisible) {
            actionCollection()->action(QStringLiteral("show_sidebar"))->setChecked(true);
        }
        m_sidebar->setFocus(Qt::ShortcutFocusReason);
    });

    {
        QAction *loc = addAction(QStringLiteral("editable_location"), i18n("Editable Location"), QStringLiteral("edit-entry"), QKeySequence(Qt::CTRL | Qt::Key_L), [this]() {
            editLocation();
        });
        ac->setDefaultShortcuts(loc, {QKeySequence(Qt::CTRL | Qt::Key_L), QKeySequence(Qt::ALT | Qt::Key_D), QKeySequence(Qt::Key_F6)});
    }
    auto *pathBar = new KToggleAction(i18n("Show Path Bar"), ac);
    ac->addAction(QStringLiteral("show_path_bar"), pathBar);
    ac->setDefaultShortcut(pathBar, QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_P));
    pathBar->setChecked(m_bottomBar->pathBarVisible());
    connect(pathBar, &QAction::toggled, this, [this](bool on) {
        m_bottomBar->setPathBarVisible(on);
    });
    auto *statusBar = new KToggleAction(i18n("Show Status Bar"), ac);
    ac->addAction(QStringLiteral("show_status_bar"), statusBar);
    ac->setDefaultShortcut(statusBar, QKeySequence(Qt::CTRL | Qt::Key_Slash));
    statusBar->setChecked(m_bottomBar->statusBarVisible());
    connect(statusBar, &QAction::toggled, this, [this](bool on) {
        m_bottomBar->setStatusBarVisible(on);
    });
    auto *fullPath = new KToggleAction(i18n("Show Full Path"), ac);
    ac->addAction(QStringLiteral("show_full_path"), fullPath);
    connect(fullPath, &QAction::toggled, this, [this](bool on) {
        m_bottomBar->navigator()->setShowFullPath(on);
    });

    // ---- Go
    addAction(QStringLiteral("go_up"), i18n("Enclosing Folder"), QStringLiteral("go-up"), QKeySequence(Qt::ALT | Qt::Key_Up), [this]() {
        if (ViewContainer *c = activeContainer()) {
            c->goUp();
        }
    });
    QAction *back = KStandardAction::back(this, [this]() { if (ViewContainer *c = activeContainer()) c->goBack(); }, ac);
    ac->setDefaultShortcuts(back, {QKeySequence(Qt::Key_Backspace), QKeySequence(Qt::ALT | Qt::Key_Left), QKeySequence(Qt::Key_Back), QKeySequence(Qt::CTRL | Qt::Key_BracketLeft)});
    QAction *fwd = KStandardAction::forward(this, [this]() { if (ViewContainer *c = activeContainer()) c->goForward(); }, ac);
    ac->setDefaultShortcuts(fwd, {QKeySequence(Qt::ALT | Qt::Key_Right), QKeySequence(Qt::Key_Forward), QKeySequence(Qt::CTRL | Qt::Key_BracketRight)});
    KStandardAction::home(this, [this]() { openUrl(QUrl::fromLocalFile(QDir::homePath())); }, ac);
    addAction(QStringLiteral("go_to_folder"), i18n("Go to Folder…"), QStringLiteral("go-jump"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G), [this]() {
        editLocation();
    });
    auto goPlace = [this](const char *name, const QString &text, const QString &icon, const QKeySequence &key, QStandardPaths::StandardLocation loc) {
        addAction(QString::fromLatin1(name), text, icon, key, [this, loc]() {
            openUrl(QUrl::fromLocalFile(QStandardPaths::writableLocation(loc)));
        });
    };
    addAction(QStringLiteral("go_recents"), i18n("Recents"), QStringLiteral("document-open-recent"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F), [this]() {
        openUrl(QUrl(QStringLiteral("recentlyused:/files?activity=:any")));
    });
    goPlace("go_documents", i18n("Documents"), QStringLiteral("folder-documents"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O), QStandardPaths::DocumentsLocation);
    goPlace("go_desktop", i18n("Desktop"), QStringLiteral("user-desktop"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D), QStandardPaths::DesktopLocation);
    goPlace("go_downloads", i18n("Downloads"), QStringLiteral("folder-download"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_L), QStandardPaths::DownloadLocation);
    addAction(QStringLiteral("go_computer"), i18n("Computer"), QStringLiteral("computer"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C), [this]() {
        openUrl(QUrl::fromLocalFile(QStringLiteral("/")));
    });
    addAction(QStringLiteral("go_network"), i18n("Network"), QStringLiteral("folder-network"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_K), [this]() {
        openUrl(QUrl(QStringLiteral("remote:/")));
    });
    addAction(QStringLiteral("go_trash"), i18n("Trash"), QStringLiteral("user-trash"), {}, [this]() {
        openUrl(QUrl(QStringLiteral("trash:/")));
    });

    auto *bookmarks = new KActionMenu(QIcon::fromTheme(QStringLiteral("bookmarks")), i18n("Bookmarks"), this);
    ac->addAction(QStringLiteral("bookmarks"), bookmarks);
    const QString bmFile = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/bookmarks.xml");
    QDir().mkpath(QFileInfo(bmFile).absolutePath());
    m_bookmarkManager = new KBookmarkManager(bmFile, this);
    m_bookmarkOwner = new BookmarkOwner(this);
    m_bookmarkMenu = new KBookmarkMenu(m_bookmarkManager, m_bookmarkOwner, bookmarks->menu());
    for (QAction *a : m_bookmarkMenu->addBookmarkAction() ? QList<QAction *>{m_bookmarkMenu->addBookmarkAction()} : QList<QAction *>{}) {
        ac->setDefaultShortcut(a, QKeySequence(Qt::CTRL | Qt::Key_B));
    }

    auto *closedTabs = new KActionMenu(QIcon::fromTheme(QStringLiteral("edit-undo")), i18n("Recently Closed Tabs"), this);
    ac->addAction(QStringLiteral("closed_tabs"), closedTabs);
    connect(closedTabs->menu(), &QMenu::aboutToShow, this, [this, closedTabs]() {
        QMenu *m = closedTabs->menu();
        m->clear();
        for (const QUrl &u : std::as_const(m_closedTabs)) {
            QAction *a = m->addAction(QIcon::fromTheme(KIO::iconNameForUrl(u)), u.toDisplayString(QUrl::PreferLocalFile));
            connect(a, &QAction::triggered, this, [this, u]() {
                m_closedTabs.removeAll(u);
                openTab(u);
            });
        }
        if (m_closedTabs.isEmpty()) {
            m->addAction(i18n("No Closed Tabs"))->setEnabled(false);
        } else {
            m->addSeparator();
            m->addAction(i18n("Empty Recently Closed Tabs"), this, [this]() {
                m_closedTabs.clear();
            });
        }
    });

    // ---- Tools
    addAction(QStringLiteral("open_terminal"), i18n("Open Terminal"), QStringLiteral("utilities-terminal"), QKeySequence(Qt::SHIFT | Qt::Key_F4), [this]() {
        openTerminal(false);
    });
    addAction(QStringLiteral("open_terminal_here"), i18n("Open Terminal Here"), QStringLiteral("utilities-terminal"), QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_F4), [this]() {
        openTerminal(true);
    });
    addAction(QStringLiteral("disk_usage"), i18n("Manage Disk Space Usage"), QStringLiteral("filelight"), {}, [this]() {
        diskUsage();
    });
    addAction(QStringLiteral("compare_files"), i18n("Compare Files"), QStringLiteral("kompare"), {}, [this]() {
        compareFiles();
    });
    auto *rcloneMenu = new KActionMenu(QIcon::fromTheme(QStringLiteral("folder-cloud")), i18n("rclone Remotes"), this);
    ac->addAction(QStringLiteral("rclone_menu"), rcloneMenu);
    rcloneMenu->setEnabled(RcloneManager::self()->available());
    connect(rcloneMenu->menu(), &QMenu::aboutToShow, this, [this, rcloneMenu]() {
        QMenu *m = rcloneMenu->menu();
        m->clear();
        RcloneManager *rc = RcloneManager::self();
        rc->refreshMounts();
        for (const QString &remote : rc->remotes()) {
            const QString mp = rc->mountPointFor(remote);
            QAction *a = m->addAction(QIcon::fromTheme(QStringLiteral("folder-cloud")),
                                      mp.isEmpty() ? i18n("Mount %1", remote) : i18n("Open %1 (%2)", remote, mp));
            connect(a, &QAction::triggered, this, [this, remote]() {
                RcloneManager *rc = RcloneManager::self();
                auto *conn = new QMetaObject::Connection;
                *conn = connect(rc, &RcloneManager::mounted, this, [this, remote, conn](const QString &r, const QString &path) {
                    if (r == remote) {
                        disconnect(*conn);
                        delete conn;
                        openUrl(QUrl::fromLocalFile(path));
                    }
                });
                rc->mount(remote);
            });
            if (rc->isOwnMount(remote)) {
                m->addAction(QIcon::fromTheme(QStringLiteral("media-eject")), i18n("Unmount %1", remote), this, [remote]() {
                    RcloneManager::self()->unmount(remote);
                });
            }
        }
        if (rc->remotes().isEmpty()) {
            m->addAction(i18n("No remotes configured (run “rclone config”)"))->setEnabled(false);
        }
        m->addSeparator();
        m->addAction(QIcon::fromTheme(QStringLiteral("view-refresh")), i18n("Reload Remotes"), this, []() {
            RcloneManager::self()->refreshRemotes();
        });
    });

    // ---- Settings
    KActionMenu *schemes = KColorSchemeMenu::createMenu(KColorSchemeManager::instance(), this);
    ac->addAction(QStringLiteral("colorscheme_menu"), schemes);
    KStandardAction::preferences(this, &MainWindow::showSettings, ac);
    auto *showToolbar = new KToggleAction(i18n("Show Toolbar"), ac);
    ac->addAction(QStringLiteral("show_toolbar"), showToolbar);
    showToolbar->setChecked(true);
    connect(showToolbar, &QAction::toggled, this, [this](bool on) {
        m_toolbar->setVisible(on);
    });
    KToggleAction *menubarAction = KStandardAction::showMenubar(this, [this](bool on) {
        menuBar()->setVisible(on);
        KConfigGroup ui(KSharedConfig::openConfig(), QStringLiteral("UI"));
        ui.writeEntry("ShowMenubar", on);
    }, ac);
    menubarAction->setChecked(false);
    {
        // Checkable: on = Scouter is the default file manager (folders + FileManager1).
        auto *def = new KToggleAction(QApplication::windowIcon(), i18n("Use Scouter as Default File Manager"), ac);
        ac->addAction(QStringLiteral("make_default_fm"), def);
        connect(def, &QAction::triggered, this, [this, def](bool on) {
            QString error;
            const bool ok = on ? DefaultFileManager::enable(&error) : DefaultFileManager::disable(&error);
            if (!ok) {
                KMessageBox::error(this, error);
            } else if (!error.isEmpty()) {
                KMessageBox::information(this, error);
            }
            def->setChecked(DefaultFileManager::isEnabled());
        });
        def->setChecked(DefaultFileManager::isEnabled());
    }

    // Item actions (service menus, Open With)
    m_fileItemActions = new KFileItemActions(this);
    m_fileItemActions->setParentWidget(this);
    connect(m_fileItemActions, &KFileItemActions::error, this, [this](const QString &msg) {
        if (ViewContainer *c = activeContainer()) {
            c->showError(msg);
        }
    });

    Q_UNUSED(container)
}

// ---------------------------------------------------------------- toolbar

void MainWindow::setupToolbar()
{
    KActionCollection *ac = actionCollection();
    m_backButton = new PillButton;
    m_backButton->setAction(ac->action(QStringLiteral("go_back")));
    m_backButton->setIconName(QStringLiteral("go-previous-symbolic"));
    m_forwardButton = new PillButton;
    m_forwardButton->setAction(ac->action(QStringLiteral("go_forward")));
    m_forwardButton->setIconName(QStringLiteral("go-next-symbolic"));
    // Up to the enclosing folder (Alt+Up), right of Back/Forward in the same pill.
    m_upButton = new PillButton;
    m_upButton->setAction(ac->action(QStringLiteral("go_up")));
    m_upButton->setIconName(QStringLiteral("go-up-symbolic"));
    QWidget *nav = m_toolbar->addPill({m_backButton, m_forwardButton, m_upButton});
    // Navigation pill goes before the title.
    auto *rowLayout = qobject_cast<QHBoxLayout *>(nav->parentWidget()->layout());
    rowLayout->insertWidget(1, nav);

    QList<PillButton *> modeButtons;
    for (const char *name : {"view_icons", "view_list", "view_columns", "view_gallery"}) {
        auto *b = new PillButton;
        b->setSegmented(true);
        b->setAction(ac->action(QString::fromLatin1(name)));
        modeButtons.append(b);
    }
    m_toolbar->trailingLayout()->addWidget(m_toolbar->addPill(modeButtons));

    auto *group = new PillButton;
    group->setIconName(QStringLiteral("view-group"));
    group->setShowArrow(true);
    group->setToolTip(i18n("Group and sort"));
    auto *groupMenu = new QMenu(this);
    groupMenu->addSection(i18n("Group By"));
    for (QAction *a : m_groupGroup->actions()) {
        groupMenu->addAction(a);
    }
    groupMenu->addSection(i18n("Sort By"));
    for (QAction *a : m_sortGroup->actions()) {
        groupMenu->addAction(a);
    }
    groupMenu->addSeparator();
    for (QAction *a : qobject_cast<KActionMenu *>(ac->action(QStringLiteral("sort_menu")))->menu()->actions()) {
        if (!a->objectName().isEmpty()) {
            groupMenu->addAction(a);
        }
    }
    group->setPopupMenu(groupMenu);
    m_toolbar->trailingLayout()->addWidget(m_toolbar->addPill({group}));

    auto *share = new PillButton;
    share->setIconName(QStringLiteral("document-share"));
    share->setToolTip(i18n("Share"));
    auto *shareMenu = new QMenu(this);
    connect(shareMenu, &QMenu::aboutToShow, this, [this, shareMenu]() {
        shareMenu->clear();
        ViewContainer *c = activeContainer();
        const KFileItemList items = c ? c->selectedItems() : KFileItemList();
        if (items.isEmpty()) {
            shareMenu->addAction(i18n("Select items to share"))->setEnabled(false);
            return;
        }
        m_fileItemActions->setItemListProperties(KFileItemListProperties(items));
        QMenu tmp;
        m_fileItemActions->addActionsTo(&tmp, KFileItemActions::MenuActionSource::Plugins);
        bool any = false;
        for (QAction *a : tmp.actions()) {
            if (a->menu() && (a->text().contains(i18n("Share"), Qt::CaseInsensitive) || a->text().contains(QLatin1String("Share")))) {
                for (QAction *sub : a->menu()->actions()) {
                    shareMenu->addAction(sub);
                }
                any = true;
            }
        }
        if (!any) {
            shareMenu->addAction(QIcon::fromTheme(QStringLiteral("mail-send")), i18n("Email…"), this, [items]() {
                QStringList args;
                for (const KFileItem &it : items) {
                    if (it.isLocalFile()) {
                        args << QStringLiteral("--attach") << it.localPath();
                    }
                }
                QProcess::startDetached(QStringLiteral("xdg-email"), args);
            });
        }
        shareMenu->addAction(actionCollection()->action(QStringLiteral("copy_location")));
    });
    share->setPopupMenu(shareMenu);

    auto *tag = new PillButton;
    tag->setIconName(QStringLiteral("tag"));
    tag->setToolTip(i18n("Tags"));
    auto *tagMenu = new QMenu(this);
    connect(tagMenu, &QMenu::aboutToShow, this, [this, tagMenu]() {
        tagMenu->clear();
        ViewContainer *c = activeContainer();
        const KFileItemList items = c ? c->selectedItems() : KFileItemList();
        if (items.isEmpty()) {
            tagMenu->addAction(i18n("Select items to tag"))->setEnabled(false);
            return;
        }
        addTagRow(tagMenu, items);
    });
    tag->setPopupMenu(tagMenu);

    auto *more = new PillButton;
    more->setIconName(QStringLiteral("view-more-horizontal-symbolic"));
    more->setToolTip(i18n("More"));
    auto *moreMenu = new QMenu(this);
    connect(moreMenu, &QMenu::aboutToShow, this, [this, moreMenu]() {
        moreMenu->clear();
        KActionCollection *ac = actionCollection();
        moreMenu->addAction(ac->action(QStringLiteral("new_folder")));
        moreMenu->addAction(ac->action(QStringLiteral("create_new")));
        moreMenu->addSeparator();
        for (const char *n : {"open_terminal_here", "show_filter_bar", "split_view", "show_terminal_panel", "show_info_panel", "show_hidden_files", "show_preview"}) {
            moreMenu->addAction(ac->action(QString::fromLatin1(n)));
        }
        moreMenu->addSeparator();
        moreMenu->addAction(ac->action(QStringLiteral("properties")));
    });
    more->setPopupMenu(moreMenu);
    m_toolbar->trailingLayout()->addWidget(m_toolbar->addPill({share, tag, more}));
}

// ---------------------------------------------------------------- state sync

void MainWindow::updateHistoryActions()
{
    ViewContainer *c = activeContainer();
    KActionCollection *ac = actionCollection();
    ac->action(QStringLiteral("go_back"))->setEnabled(c && c->canGoBack());
    ac->action(QStringLiteral("go_forward"))->setEnabled(c && c->canGoForward());
    ac->action(QStringLiteral("go_up"))->setEnabled(c && KIO::upUrl(c->url()).isValid() && !KIO::upUrl(c->url()).matches(c->url(), QUrl::StripTrailingSlash));
}

void MainWindow::updateViewActions()
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    KActionCollection *ac = actionCollection();
    for (QAction *a : m_viewModeGroup->actions()) {
        a->setChecked(a->data().toInt() == int(c->mode()));
    }
    for (QAction *a : m_sortGroup->actions()) {
        a->setChecked(a->data().toInt() == c->sortColumn());
    }
    for (QAction *a : m_groupGroup->actions()) {
        a->setChecked(a->data().toInt() == int(c->groupBy()));
    }
    if (QMenu *sm = qobject_cast<KActionMenu *>(ac->action(QStringLiteral("sort_menu")))->menu()) {
        for (QAction *a : sm->actions()) {
            if (a->objectName() == QLatin1String("sort_descending")) a->setChecked(c->sortOrder() == Qt::DescendingOrder);
            if (a->objectName() == QLatin1String("sort_folders_first")) a->setChecked(c->foldersFirst());
        }
    }
    ac->action(QStringLiteral("show_preview"))->setChecked(c->showPreviews());
    ac->action(QStringLiteral("show_hidden_files"))->setChecked(c->showHidden());
    ac->action(QStringLiteral("act_as_admin"))->setChecked(c->url().scheme() == QLatin1String("admin"));
    ac->action(QStringLiteral("toggle_selection_mode"))->setChecked(c->selectionModeEnabled());
    updateStatus();
}

void MainWindow::updateActions()
{
    ViewContainer *c = activeContainer();
    KActionCollection *ac = actionCollection();
    const KFileItemList items = c ? c->selectedItems() : KFileItemList();
    const KFileItemListProperties props(items);
    const bool has = !items.isEmpty();
    const bool inTrash = c && c->url().scheme() == QLatin1String("trash");
    const KFileItem root = c ? c->rootItem() : KFileItem();
    const bool dirWritable = c && (root.isNull() ? c->url().isLocalFile() : root.isWritable());

    ac->action(QStringLiteral("open_items"))->setEnabled(has);
    ac->action(QStringLiteral("rename"))->setEnabled(has && props.supportsMoving() && !inTrash);
    ac->action(QStringLiteral("duplicate"))->setEnabled(has && props.supportsReading() && dirWritable && !inTrash);
    ac->action(QStringLiteral("move_to_trash"))->setEnabled(has && props.supportsMoving() && props.isLocal() && !inTrash);
    ac->action(QStringLiteral("delete"))->setEnabled(has && props.supportsDeleting());
    ac->action(QStringLiteral("restore_from_trash"))->setEnabled(has && inTrash);
    ac->action(QStringLiteral("edit_cut"))->setEnabled(has && props.supportsMoving());
    ac->action(QStringLiteral("edit_copy"))->setEnabled(has && props.supportsReading());
    ac->action(QStringLiteral("compress_zip"))->setEnabled(has && props.isLocal() && !inTrash);
    bool archives = has;
    for (const KFileItem &it : items) {
        const QString mt = it.mimetype();
        if (!(mt.contains(QLatin1String("zip")) || mt.contains(QLatin1String("tar")) || mt.contains(QLatin1String("7z")) || mt.contains(QLatin1String("rar"))
              || mt.contains(QLatin1String("compressed")) || mt.contains(QLatin1String("archive")))) {
            archives = false;
            break;
        }
    }
    ac->action(QStringLiteral("extract_here"))->setEnabled(archives && props.isLocal());
    ac->action(QStringLiteral("show_target"))->setEnabled(items.size() == 1 && items.constFirst().isLink());
    ac->action(QStringLiteral("new_folder"))->setEnabled(dirWritable);
    ac->action(QStringLiteral("new_folder_with_selection"))->setEnabled(has && dirWritable && props.supportsMoving());
    ac->action(QStringLiteral("create_new"))->setEnabled(dirWritable);
    const QMimeData *clip = QApplication::clipboard()->mimeData();
    ac->action(QStringLiteral("edit_paste"))->setEnabled(dirWritable && clip && KIO::canPasteMimeData(clip));
    const bool split = currentPage() && currentPage()->containers().size() > 1;
    ac->action(QStringLiteral("copy_to_inactive_split_view"))->setEnabled(split && has);
    ac->action(QStringLiteral("move_to_inactive_split_view"))->setEnabled(split && has && props.supportsMoving());
    ac->action(QStringLiteral("popout_split_view"))->setEnabled(split);
    ac->action(QStringLiteral("move_to_tabs_split_view"))->setEnabled(split);
    ac->action(QStringLiteral("focus_other_view"))->setEnabled(split);
    ac->action(QStringLiteral("split_view"))->setText(split ? i18n("Close Split") : i18n("Split"));
    ac->action(QStringLiteral("compare_files"))->setEnabled(items.size() == 2);
    ac->action(QStringLiteral("quick_look"))->setEnabled(has);
    ac->action(QStringLiteral("undo_close_tab"))->setEnabled(!m_closedTabs.isEmpty());
}

// ---------------------------------------------------------------- context menus

void MainWindow::addTagRow(QMenu *menu, const KFileItemList &items)
{
    QList<QUrl> urls;
    for (const KFileItem &it : items) {
        urls.append(it.mostLocalUrl());
    }
    auto *row = new QWidget(menu);
    auto *l = new QHBoxLayout(row);
    l->setContentsMargins(14, 4, 14, 4);
    l->setSpacing(6);
    for (const QString &tag : Theme::colorTags()) {
        auto *b = new QToolButton(row);
        bool all = true;
        for (const QUrl &u : urls) {
            if (!u.isLocalFile() || !Tags::tagsFor(u.toLocalFile()).contains(tag)) {
                all = false;
                break;
            }
        }
        const QColor c = Theme::tagColor(tag);
        QPixmap pm(QSize(20, 20) * devicePixelRatioF());
        pm.setDevicePixelRatio(devicePixelRatioF());
        pm.fill(Qt::transparent);
        {
            QPainter p(&pm);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(all ? QPen(palette().color(QPalette::Text), 2) : Qt::NoPen);
            p.setBrush(c);
            p.drawEllipse(QRectF(3, 3, 14, 14));
        }
        b->setIcon(QIcon(pm));
        b->setIconSize(QSize(20, 20));
        b->setAutoRaise(true);
        b->setToolTip(tag);
        connect(b, &QToolButton::clicked, menu, [menu, urls, tag]() {
            Tags::toggleTag(urls, tag);
            menu->close();
        });
        l->addWidget(b);
    }
    auto *wa = new QWidgetAction(menu);
    wa->setDefaultWidget(row);
    menu->addAction(wa);
    QAction *more = menu->addAction(QIcon::fromTheme(QStringLiteral("tag")), i18n("Tags…"));
    connect(more, &QAction::triggered, this, [this, urls]() {
        // Free-form tags editor (comma separated), shares storage with Dolphin.
        QDialog dlg(this);
        dlg.setWindowTitle(i18n("Tags"));
        auto *v = new QVBoxLayout(&dlg);
        auto *edit = new QLineEdit(&dlg);
        QStringList current;
        if (urls.size() == 1 && urls.constFirst().isLocalFile()) {
            current = Tags::tagsFor(urls.constFirst().toLocalFile());
        }
        edit->setText(current.join(QStringLiteral(", ")));
        edit->setPlaceholderText(i18n("Comma-separated tags"));
        v->addWidget(edit);
        auto *ok = new QToolButton(&dlg);
        ok->setText(i18n("Apply"));
        v->addWidget(ok);
        connect(ok, &QToolButton::clicked, &dlg, &QDialog::accept);
        connect(edit, &QLineEdit::returnPressed, &dlg, &QDialog::accept);
        if (dlg.exec() == QDialog::Accepted) {
            QStringList tags;
            for (const QString &t : edit->text().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                tags << t.trimmed();
            }
            for (const QUrl &u : urls) {
                if (u.isLocalFile()) {
                    Tags::setTags(u.toLocalFile(), tags);
                }
            }
            Q_EMIT Tags::self()->tagsChanged(urls);
        }
    });
}

void MainWindow::showItemContextMenu(const QPoint &pos, const KFileItemList &items)
{
    if (pos.isNull()) {
        return;
    }
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    updateActions();
    KActionCollection *ac = actionCollection();
    const KFileItemListProperties props(items);
    const bool inTrash = c->url().scheme() == QLatin1String("trash");
    const bool single = items.size() == 1;
    const KFileItem first = items.constFirst();

    QMenu menu(this);
    if (inTrash) {
        menu.addAction(ac->action(QStringLiteral("restore_from_trash")));
        menu.addAction(ac->action(QStringLiteral("delete")));
        menu.addSeparator();
        menu.addAction(ac->action(QStringLiteral("empty_trash")));
        menu.addSeparator();
        menu.addAction(ac->action(QStringLiteral("properties")));
        menu.exec(pos);
        return;
    }

    menu.addAction(QIcon::fromTheme(QStringLiteral("document-open")), i18n("Open"), this, [c, items]() {
        c->openItems(items);
    });
    if (single && !first.isDir() && first.isLocalFile() && first.isExecutable() && !first.isDesktopFile()) {
        menu.addAction(QIcon::fromTheme(QStringLiteral("system-run")), i18n("Run Executable"), this, [c, items]() {
            c->openItems(items, true);
        });
    }
    if (props.isDirectory()) {
        menu.addAction(QIcon::fromTheme(QStringLiteral("tab-new")), i18n("Open in New Tab"), this, [this, items]() {
            for (const KFileItem &it : items) {
                openTab(it.url(), false);
            }
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("window-new")), i18n("Open in New Window"), this, [items]() {
            QList<QUrl> urls;
            for (const KFileItem &it : items) {
                urls << it.url();
            }
            openWindow(urls);
        });
    }
    m_fileItemActions->setItemListProperties(props);
    QAction *openWithAnchor = menu.addSeparator();
    m_fileItemActions->insertOpenWithActionsTo(openWithAnchor, &menu, {});
    menu.addSeparator();

    menu.addAction(ac->action(QStringLiteral("edit_cut")));
    menu.addAction(ac->action(QStringLiteral("edit_copy")));
    menu.addAction(ac->action(QStringLiteral("copy_location")));
    if (single && first.isDir()) {
        QAction *pasteInto = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-paste")), i18n("Paste Into Folder"), this, [this, first]() {
            KIO::Job *job = KIO::paste(QApplication::clipboard()->mimeData(), first.url());
            KJobWidgets::setWindow(job, this);
        });
        const QMimeData *clip = QApplication::clipboard()->mimeData();
        pasteInto->setEnabled(clip && KIO::canPasteMimeData(clip) && first.isWritable());
    }
    menu.addAction(ac->action(QStringLiteral("duplicate")));
    menu.addAction(ac->action(QStringLiteral("rename")));
    menu.addSeparator();
    if (QApplication::keyboardModifiers() & Qt::ShiftModifier || !props.isLocal()) {
        menu.addAction(ac->action(QStringLiteral("delete")));
    } else {
        menu.addAction(ac->action(QStringLiteral("move_to_trash")));
    }
    menu.addSeparator();
    if (ac->action(QStringLiteral("compress_zip"))->isEnabled()) {
        menu.addAction(ac->action(QStringLiteral("compress_zip")));
    }
    if (ac->action(QStringLiteral("extract_here"))->isEnabled()) {
        menu.addAction(ac->action(QStringLiteral("extract_here")));
    }
    menu.addAction(ac->action(QStringLiteral("new_folder_with_selection")));
    if (single && first.isLink()) {
        menu.addAction(ac->action(QStringLiteral("show_target")));
    }
    if (props.isLocal()) {
        menu.addSeparator();
        addTagRow(&menu, items);
    }
    menu.addSeparator();
    // Service menus and plugins: Ark, Konsole "Run In Konsole", Send to Claude, Share, Activities…
    m_fileItemActions->addActionsTo(&menu, KFileItemActions::MenuActionSource::Services | KFileItemActions::MenuActionSource::Plugins);
    menu.addSeparator();
    if (single && first.isDir()) {
        menu.addAction(ac->action(QStringLiteral("add_to_places")));
        menu.addAction(QIcon::fromTheme(QStringLiteral("utilities-terminal")), i18n("Open Terminal Here"), this, [first]() {
            auto *job = new KTerminalLauncherJob(QString());
            job->setWorkingDirectory(first.localPath().isEmpty() ? first.url().toLocalFile() : first.localPath());
            job->start();
        });
    }
    menu.addAction(ac->action(QStringLiteral("properties")));
    menu.exec(pos);
}

void MainWindow::addViewOptionsTo(QMenu *menu)
{
    KActionCollection *ac = actionCollection();
    QMenu *view = menu->addMenu(QIcon::fromTheme(QStringLiteral("view-choose")), i18n("View"));
    for (QAction *a : m_viewModeGroup->actions()) {
        view->addAction(a);
    }
    menu->addAction(ac->action(QStringLiteral("sort_menu")));
    menu->addAction(ac->action(QStringLiteral("group_menu")));
    menu->addAction(ac->action(QStringLiteral("show_hidden_files")));
    menu->addAction(ac->action(QStringLiteral("show_preview")));
}

void MainWindow::showEmptyContextMenu(const QPoint &pos)
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    updateActions();
    KActionCollection *ac = actionCollection();
    QMenu menu(this);
    const bool inTrash = c->url().scheme() == QLatin1String("trash");
    if (inTrash) {
        menu.addAction(ac->action(QStringLiteral("empty_trash")));
        menu.addSeparator();
        addViewOptionsTo(&menu);
        menu.exec(pos);
        return;
    }
    menu.addAction(ac->action(QStringLiteral("new_folder")));
    m_newFileMenu->setWorkingDirectory(c->url());
    menu.addAction(m_newFileMenu);
    menu.addSeparator();
    menu.addAction(ac->action(QStringLiteral("edit_paste")));
    menu.addSeparator();
    addViewOptionsTo(&menu);
    menu.addSeparator();
    menu.addAction(ac->action(QStringLiteral("open_terminal")));
    const KFileItem root = c->rootItem();
    if (!root.isNull()) {
        m_fileItemActions->setItemListProperties(KFileItemListProperties({root}));
        m_fileItemActions->addActionsTo(&menu, KFileItemActions::MenuActionSource::Services | KFileItemActions::MenuActionSource::Plugins);
    }
    menu.addSeparator();
    menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy-path")), i18n("Copy Path"), this, [c]() {
        const QUrl url = c->url();
        QApplication::clipboard()->setText(url.isLocalFile() ? url.toLocalFile() : url.toDisplayString(QUrl::PreferLocalFile));
    });
    menu.addAction(ac->action(QStringLiteral("add_to_places")));
    menu.addAction(QIcon::fromTheme(QStringLiteral("document-properties")), i18n("Properties"), this, [this, c]() {
        KPropertiesDialog::showDialog(c->url(), this);
    });
    menu.exec(pos);
}

// ---------------------------------------------------------------- operations

void MainWindow::copySelection(bool cut)
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    const KFileItemList items = c->selectedItems();
    if (items.isEmpty()) {
        return;
    }
    QList<QUrl> urls;
    QList<QUrl> local;
    for (const KFileItem &it : items) {
        urls << it.url();
        local << it.mostLocalUrl();
    }
    auto *mime = new QMimeData;
    KUrlMimeData::setUrls(urls, local, mime);
    KIO::setClipboardDataCut(mime, cut);
    QApplication::clipboard()->setMimeData(mime);
    updateActions();
}

void MainWindow::paste()
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    const QMimeData *mime = QApplication::clipboard()->mimeData();
    if (!mime) {
        return;
    }
    const bool cut = KIO::isClipboardDataCut(mime);
    KIO::Job *job = KIO::paste(mime, c->url());
    KJobWidgets::setWindow(job, this);
    QList<QUrl> pasted;
    for (const QUrl &u : KUrlMimeData::urlsFromMimeData(mime)) {
        QUrl dest = c->url();
        dest.setPath(dest.path() + (dest.path().endsWith(QLatin1Char('/')) ? QString() : QStringLiteral("/")) + u.fileName());
        pasted << dest;
    }
    connect(job, &KJob::result, this, [c, cut, pasted](KJob *j) {
        if (!j->error()) {
            if (cut) {
                QApplication::clipboard()->clear();
            }
            c->selectUrls(pasted);
        }
    });
}

void MainWindow::copyLocation()
{
    QStringList paths;
    for (const QUrl &u : selectedUrls()) {
        paths << u.toDisplayString(QUrl::PreferLocalFile);
    }
    if (paths.isEmpty() && activeContainer()) {
        paths << activeContainer()->url().toDisplayString(QUrl::PreferLocalFile);
    }
    QApplication::clipboard()->setText(paths.join(QLatin1Char('\n')));
}

void MainWindow::duplicate()
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    QList<QUrl> created;
    for (const KFileItem &it : c->selectedItems()) {
        const QUrl src = it.url();
        const QString name = src.fileName();
        const QUrl dir = src.adjusted(QUrl::RemoveFilename);
        QString base = name;
        QString ext;
        if (!it.isDir()) {
            const QString suffix = QMimeDatabase().suffixForFileName(name);
            const int dot = suffix.isEmpty() ? name.lastIndexOf(QLatin1Char('.')) : name.size() - suffix.size() - 1;
            if (dot > 0) {
                base = name.left(dot);
                ext = name.mid(dot);
            }
        }
        QString candidate = base + i18nc("suffix for duplicated files", " copy") + ext;
        QUrl dest = dir;
        dest.setPath(dest.path() + candidate);
        if (QFileInfo::exists(dest.toLocalFile()) || !dest.isLocalFile()) {
            candidate = KFileUtils::suggestName(dir, candidate);
            dest = dir;
            dest.setPath(dest.path() + candidate);
        }
        KIO::CopyJob *job = KIO::copyAs(src, dest);
        KJobWidgets::setWindow(job, this);
        KIO::FileUndoManager::self()->recordCopyJob(job);
        created << dest;
    }
    c->selectUrls(created);
}

void MainWindow::trashOrDelete(bool forceDelete)
{
    const QList<QUrl> urls = selectedUrls();
    if (urls.isEmpty()) {
        return;
    }
    ViewContainer *c = activeContainer();
    const bool canTrash = c && c->url().scheme() != QLatin1String("trash") && c->selectedItems().constFirst().isLocalFile();
    auto *job = new KIO::DeleteOrTrashJob(urls, (forceDelete || !canTrash) ? KIO::AskUserActionInterface::Delete : KIO::AskUserActionInterface::Trash,
                                          KIO::AskUserActionInterface::DefaultConfirmation, this);
    KJobWidgets::setWindow(job, this);
    job->start();
}

void MainWindow::newFolder()
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    const QUrl dir = c->url();
    QString name = i18n("untitled folder");
    QUrl dest = dir;
    dest.setPath(dest.path() + (dest.path().endsWith(QLatin1Char('/')) ? QString() : QStringLiteral("/")) + name);
    if (dest.isLocalFile() && QFileInfo::exists(dest.toLocalFile())) {
        name = KFileUtils::suggestName(dir, name);
        dest = dir;
        dest.setPath(dest.path() + (dest.path().endsWith(QLatin1Char('/')) ? QString() : QStringLiteral("/")) + name);
    }
    KIO::SimpleJob *job = KIO::mkdir(dest);
    KJobWidgets::setWindow(job, this);
    KIO::FileUndoManager::self()->recordJob(KIO::FileUndoManager::Mkdir, {}, dest, job);
    connect(job, &KJob::result, this, [c, dest](KJob *j) {
        if (!j->error()) {
            c->selectUrls({dest}, true);
        } else {
            c->showError(j->errorString());
        }
    });
}

void MainWindow::newFolderWithSelection()
{
    ViewContainer *c = activeContainer();
    const QList<QUrl> urls = selectedUrls();
    if (!c || urls.isEmpty()) {
        return;
    }
    const QUrl dir = c->url();
    const QString name = KFileUtils::suggestName(dir, i18n("New Folder With Items"));
    QUrl dest = dir;
    dest.setPath(dest.path() + (dest.path().endsWith(QLatin1Char('/')) ? QString() : QStringLiteral("/")) + name);
    KIO::SimpleJob *mk = KIO::mkdir(dest);
    KJobWidgets::setWindow(mk, this);
    KIO::FileUndoManager::self()->recordJob(KIO::FileUndoManager::Mkdir, {}, dest, mk);
    connect(mk, &KJob::result, this, [this, c, dest, urls](KJob *j) {
        if (j->error()) {
            c->showError(j->errorString());
            return;
        }
        KIO::CopyJob *mv = KIO::move(urls, dest);
        KJobWidgets::setWindow(mv, this);
        KIO::FileUndoManager::self()->recordCopyJob(mv);
        connect(mv, &KJob::result, this, [c, dest](KJob *) {
            c->selectUrls({dest}, true);
        });
    });
}

void MainWindow::compressSelection()
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    const KFileItemList items = c->selectedItems();
    if (items.isEmpty() || !c->url().isLocalFile()) {
        return;
    }
    const QString dir = c->url().toLocalFile();
    QString name = items.size() == 1 ? items.constFirst().name() + QStringLiteral(".zip") : i18n("Archive.zip");
    if (QFileInfo::exists(dir + QLatin1Char('/') + name)) {
        name = KFileUtils::suggestName(c->url(), name);
    }
    const QString zip = QStandardPaths::findExecutable(QStringLiteral("zip"));
    QStringList args{QStringLiteral("-r"), QStringLiteral("-y"), QStringLiteral("-q"), name, QStringLiteral("--")};
    for (const KFileItem &it : items) {
        args << it.name();
    }
    const QUrl result = QUrl::fromLocalFile(dir + QLatin1Char('/') + name);
    if (zip.isEmpty()) {
        // Fall back to Ark's batch mode.
        QProcess::startDetached(QStringLiteral("ark"), QStringList{QStringLiteral("--batch"), QStringLiteral("--add-to"), dir + QLatin1Char('/') + name} + [&]() {
            QStringList p;
            for (const KFileItem &it : items) p << it.localPath();
            return p;
        }());
        return;
    }
    auto *proc = new QProcess(this);
    proc->setWorkingDirectory(dir);
    proc->setProcessChannelMode(QProcess::MergedChannels);
    m_bottomBar->setStatus(i18n("Compressing…"));
    connect(proc, &QProcess::finished, this, [this, proc, c, result](int code) {
        const QString out = QString::fromUtf8(proc->readAll());
        proc->deleteLater();
        if (code != 0) {
            c->showError(i18n("Compression failed: %1", out.trimmed()));
        } else {
            c->selectUrls({result});
        }
        updateStatus();
    });
    proc->start(zip, args);
}

void MainWindow::extractSelection()
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    const QString dir = c->url().toLocalFile();
    const QString ark = QStandardPaths::findExecutable(QStringLiteral("ark"));
    for (const KFileItem &it : c->selectedItems()) {
        if (!ark.isEmpty()) {
            QProcess::startDetached(ark, {QStringLiteral("--batch"), QStringLiteral("--autosubfolder"), QStringLiteral("--destination"), dir, it.localPath()});
        } else if (it.mimetype() == QLatin1String("application/zip")) {
            QProcess::startDetached(QStringLiteral("unzip"), {QStringLiteral("-o"), it.localPath(), QStringLiteral("-d"), dir});
        }
    }
}

void MainWindow::restoreFromTrash()
{
    const QList<QUrl> urls = selectedUrls();
    if (urls.isEmpty()) {
        return;
    }
    KIO::RestoreJob *job = KIO::restoreFromTrash(urls);
    KJobWidgets::setWindow(job, this);
    job->uiDelegate()->setAutoErrorHandlingEnabled(true);
}

void MainWindow::showProperties()
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    const KFileItemList items = c->selectedItems();
    if (items.isEmpty()) {
        KPropertiesDialog::showDialog(c->url(), this);
    } else {
        KPropertiesDialog::showDialog(items, this);
    }
}

void MainWindow::showTarget()
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    const KFileItemList items = c->selectedItems();
    if (items.size() != 1 || !items.constFirst().isLink()) {
        return;
    }
    const KFileItem &it = items.constFirst();
    QUrl target = it.url().resolved(QUrl::fromUserInput(it.linkDest(), it.url().adjusted(QUrl::RemoveFilename).toLocalFile(), QUrl::AssumeLocalFile));
    if (it.isLocalFile()) {
        target = QUrl::fromLocalFile(QFileInfo(it.localPath()).symLinkTarget());
    }
    c->setUrl(target.adjusted(QUrl::RemoveFilename | QUrl::StripTrailingSlash));
    c->selectUrls({target});
}

void MainWindow::addToPlaces()
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    const KFileItemList items = c->selectedItems();
    if (items.size() == 1 && items.constFirst().isDir()) {
        m_places->addPlace(items.constFirst().name(), items.constFirst().url(), QString(), QCoreApplication::applicationName());
    } else {
        const QUrl u = c->url();
        m_places->addPlace(u.fileName().isEmpty() ? u.toDisplayString() : u.fileName(), u, QString(), QCoreApplication::applicationName());
    }
}

void MainWindow::copyOrMoveToOtherView(bool move)
{
    TabPage *p = currentPage();
    if (!p || !p->other()) {
        return;
    }
    const QList<QUrl> urls = selectedUrls();
    if (urls.isEmpty()) {
        return;
    }
    KIO::CopyJob *job = move ? KIO::move(urls, p->other()->url()) : KIO::copy(urls, p->other()->url());
    KJobWidgets::setWindow(job, this);
    KIO::FileUndoManager::self()->recordCopyJob(job);
}

void MainWindow::openTerminal(bool here)
{
    ViewContainer *c = activeContainer();
    QString dir = QDir::homePath();
    if (c) {
        QUrl u = c->url();
        if (here) {
            const KFileItemList sel = c->selectedItems();
            if (sel.size() == 1 && sel.constFirst().isDir()) {
                u = sel.constFirst().mostLocalUrl();
            }
        }
        if (u.isLocalFile()) {
            dir = u.toLocalFile();
        } else if (!c->rootItem().localPath().isEmpty()) {
            dir = c->rootItem().localPath();
        }
    }
    auto *job = new KTerminalLauncherJob(QString());
    job->setWorkingDirectory(dir);
    job->start();
}

void MainWindow::diskUsage()
{
    ViewContainer *c = activeContainer();
    const QString path = c && c->url().isLocalFile() ? c->url().toLocalFile() : QDir::homePath();
    if (!QStandardPaths::findExecutable(QStringLiteral("filelight")).isEmpty()) {
        auto *job = new KIO::CommandLauncherJob(QStringLiteral("filelight"), {path}, this);
        job->setDesktopName(QStringLiteral("org.kde.filelight"));
        job->start();
    } else if (!QStandardPaths::findExecutable(QStringLiteral("baobab")).isEmpty()) {
        QProcess::startDetached(QStringLiteral("baobab"), {path});
    } else {
        KMessageBox::information(this, i18n("Install Filelight to analyze disk usage."));
    }
}

void MainWindow::compareFiles()
{
    const QList<QUrl> urls = selectedUrls();
    if (urls.size() != 2) {
        return;
    }
    for (const char *tool : {"kompare", "meld", "kdiff3"}) {
        const QString exe = QStandardPaths::findExecutable(QString::fromLatin1(tool));
        if (!exe.isEmpty()) {
            QProcess::startDetached(exe, {urls[0].toDisplayString(QUrl::PreferLocalFile), urls[1].toDisplayString(QUrl::PreferLocalFile)});
            return;
        }
    }
    KMessageBox::information(this, i18n("Install Kompare, Meld or KDiff3 to compare files."));
}

void MainWindow::toggleAdmin(bool on)
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    QUrl u = c->url();
    if (on && u.isLocalFile()) {
        u.setScheme(QStringLiteral("admin"));
        c->setUrl(u);
    } else if (!on && u.scheme() == QLatin1String("admin")) {
        u.setScheme(QStringLiteral("file"));
        c->setUrl(u);
    }
}

void MainWindow::startSearch(const QString &text)
{
    ViewContainer *c = activeContainer();
    if (!c || text.trimmed().isEmpty()) {
        return;
    }
    QUrl base = c->url();
    if (base.scheme() == QLatin1String("baloosearch") || base.scheme() == QLatin1String("filenamesearch")) {
        base = m_preSearchUrl;
    } else {
        m_preSearchUrl = base;
    }
    QUrl searchUrl;
    Baloo::IndexerConfig cfg;
    if (base.isLocalFile() && cfg.fileIndexingEnabled() && cfg.shouldBeIndexed(base.toLocalFile())) {
        Baloo::Query q;
        q.setSearchString(text);
        q.setIncludeFolder(base.toLocalFile());
        searchUrl = q.toSearchUrl(i18n("Search"));
    } else {
        searchUrl = QUrl(QStringLiteral("filenamesearch:"));
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("search"), text);
        query.addQueryItem(QStringLiteral("url"), base.toString(QUrl::FullyEncoded));
        query.addQueryItem(QStringLiteral("checkContent"), QStringLiteral("yes"));
        query.addQueryItem(QStringLiteral("title"), i18n("Search"));
        searchUrl.setQuery(query);
    }
    c->setUrl(searchUrl);
    updateTitle();
}

void MainWindow::endSearch()
{
    ViewContainer *c = activeContainer();
    if (!c || m_preSearchUrl.isEmpty()) {
        return;
    }
    const QString scheme = c->url().scheme();
    if (scheme == QLatin1String("baloosearch") || scheme == QLatin1String("filenamesearch")) {
        c->setUrl(m_preSearchUrl);
    }
    m_preSearchUrl.clear();
}

void MainWindow::editLocation()
{
    m_bottomBar->setPathBarVisible(true);
    actionCollection()->action(QStringLiteral("show_path_bar"))->setChecked(true);
    KUrlNavigator *nav = m_bottomBar->navigator();
    nav->setUrlEditable(true);
    nav->setFocus();
    if (nav->editor()) {
        nav->editor()->lineEdit()->selectAll();
    }
}

void MainWindow::quickLook()
{
    ViewContainer *c = activeContainer();
    if (!c) {
        return;
    }
    if (m_quickLook) {
        m_quickLook->close();
        return;
    }
    const KFileItemList items = c->selectedItems();
    if (items.isEmpty()) {
        return;
    }
    auto *dlg = new QDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(items.constFirst().name());
    auto *v = new QVBoxLayout(dlg);
    v->setContentsMargins(0, 0, 0, 0);
    auto *pane = new PreviewPane(PreviewPane::Style::Gallery, dlg);
    v->addWidget(pane);
    dlg->resize(720, 560);
    pane->setItems({items.constFirst()});
    // Space or Escape closes, like Quick Look.
    auto *close = new QAction(dlg);
    close->setShortcuts({QKeySequence(Qt::Key_Space), QKeySequence(Qt::Key_Escape)});
    connect(close, &QAction::triggered, dlg, &QDialog::close);
    dlg->addAction(close);
    m_quickLook = dlg;
    dlg->show();
}

void MainWindow::showSettings()
{
    auto *dlg = new SettingsDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->show();
}
