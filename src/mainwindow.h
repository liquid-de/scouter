#pragma once

#include <KXmlGuiWindow>
#include <KFileItem>
#include <QPointer>
#include <QSplitter>
#include <QUrl>

class BottomBar;
class FramelessHelper;
class KActionMenu;
class KBookmarkManager;
class KBookmarkMenu;
class KFileItemActions;
class KFilePlacesModel;
class KNewFileMenu;
class KToggleAction;
class PillButton;
class PreviewPane;
class QActionGroup;
class QStackedWidget;
class QTabBar;
class RootFrame;
class Sidebar;
class SidebarHandle;
class SidebarPanel;
class TerminalPanel;
class ToolbarArea;
#include "view/viewcontainer.h"
#include "launch.h"
class WindowButtons;
class BookmarkOwner;

// One tab: one or two panes side by side (split view).
class TabPage : public QSplitter
{
    Q_OBJECT
public:
    explicit TabPage(QWidget *parent = nullptr);
    QList<ViewContainer *> containers() const { return m_containers; }
    ViewContainer *active() const;
    ViewContainer *other() const;
    void setActive(ViewContainer *c);
    void addContainer(ViewContainer *c);
    void removeContainer(ViewContainer *c);

Q_SIGNALS:
    void activeChanged(ViewContainer *c);

private:
    QList<ViewContainer *> m_containers;
    QPointer<ViewContainer> m_active;
};

class MainWindow : public KXmlGuiWindow
{
    Q_OBJECT
public:
    // No tabs = the home folder. Default-constructible for kRestoreMainWindows().
    explicit MainWindow(const QList<Launch::Tab> &tabs = {}, KFilePlacesModel *places = nullptr);
    ~MainWindow() override;

    // The "New windows open:" folder from Settings.
    static QUrl homeUrl();

    // Inserts after the current tab, or at `at` when given; returns the new index.
    int openTab(const QUrl &url, bool activate = true, int at = -1);
    void openUrl(const QUrl &url);
    void selectInNewTab(const QUrl &fileUrl);
    ViewContainer *activeContainer() const;

    static MainWindow *openWindow(const QList<QUrl> &urls);
    static MainWindow *openWindow(const QList<Launch::Tab> &tabs);
    void openTabSpec(const Launch::Tab &tab, bool activate = true);

    // Session management (KMainWindow calls these; public for tests): the tabs, their
    // split panes and folders, the active pane of each tab and the current tab.
    void saveProperties(KConfigGroup &group) override;
    void readProperties(const KConfigGroup &group) override;
    // What saveProperties() would store, as tabs.
    QList<Launch::Tab> tabState(int *currentTab = nullptr, QList<int> *activePanes = nullptr) const;

protected:
    bool queryClose() override;
    void changeEvent(QEvent *e) override;
    void showEvent(QShowEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    // layout
    void buildUi();
    void layoutChrome();
    void updateToolbarInset();
    void updateTitle();
    void updateStatus();
    void updateActions();
    void updateHistoryActions();
    void updateViewActions();
    void setSidebarVisible(bool visible);
    void setInfoPanelVisible(bool visible);
    void setTerminalVisible(bool visible);
    void connectContainer(ViewContainer *c);
    ViewContainer *createContainer(const QUrl &url);
    TabPage *currentPage() const;
    void onActiveContainerChanged();
    void closeTab(int index);
    void removeAllTabs();
    void toggleSplit();
    void splitToTabs();
    void popOut();
    void saveSession();

    // actions
    void setupActions();
    void setupToolbar();
    QAction *addAction(const QString &name, const QString &text, const QString &icon, const QKeySequence &shortcut, std::function<void()> slot);
    void showItemContextMenu(const QPoint &pos, const KFileItemList &items);
    void showEmptyContextMenu(const QPoint &pos);
    void addViewOptionsTo(QMenu *menu);
    QMenu *buildTagMenu(const KFileItemList &items, QWidget *parent);
    void addTagRow(QMenu *menu, const KFileItemList &items);

    // operations
    QList<QUrl> selectedUrls() const;
    void copySelection(bool cut);
    void paste();
    void copyLocation();
    void duplicate();
    void trashOrDelete(bool forceDelete);
    void newFolder();
    void newFolderWithSelection();
    void compressSelection();
    void extractSelection();
    void showProperties();
    void showTarget();
    void addToPlaces();
    void copyOrMoveToOtherView(bool move);
    void openTerminal(bool here);
    void diskUsage();
    void compareFiles();
    void toggleAdmin(bool on);
    void startSearch(const QString &text);
    void endSearch();
    void quickLook();
    void restoreFromTrash();
    void showSettings();
    void editLocation();

    KFilePlacesModel *m_places = nullptr;
    FramelessHelper *m_frameless = nullptr;
    RootFrame *m_root = nullptr;
    SidebarPanel *m_sidebarPanel = nullptr;
    Sidebar *m_sidebar = nullptr;
    SidebarHandle *m_sidebarHandle = nullptr;
    WindowButtons *m_windowButtons = nullptr;
    QWidget *m_content = nullptr;
    ToolbarArea *m_toolbar = nullptr;
    QSplitter *m_hsplit = nullptr; // [vsplit | info]
    QSplitter *m_vsplit = nullptr; // [tabs | terminal]
    QStackedWidget *m_tabStack = nullptr;
    QTabBar *m_tabBar = nullptr;
    TerminalPanel *m_terminal = nullptr;
    PreviewPane *m_infoPanel = nullptr;
    BottomBar *m_bottomBar = nullptr;
    int m_sidebarWidth = 220;
    bool m_sidebarVisible = true;
    int m_dragStartWidth = 0;
    int m_dragStartX = -1;

    KFileItemActions *m_fileItemActions = nullptr;
    KNewFileMenu *m_newFileMenu = nullptr;
    KBookmarkManager *m_bookmarkManager = nullptr;
    KBookmarkMenu *m_bookmarkMenu = nullptr;
    BookmarkOwner *m_bookmarkOwner = nullptr;
    QList<QUrl> m_closedTabs;
    QUrl m_preSearchUrl;
    QPointer<QWidget> m_quickLook;

    PillButton *m_backButton = nullptr;
    PillButton *m_forwardButton = nullptr;
    PillButton *m_upButton = nullptr;
    QActionGroup *m_viewModeGroup = nullptr;
    QActionGroup *m_sortGroup = nullptr;
    QActionGroup *m_groupGroup = nullptr;
};
