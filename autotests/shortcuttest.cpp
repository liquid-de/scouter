#include "mainwindow.h"
#include "titlebar/toolbararea.h"
#include "view/fileitemdelegate.h"
#include "view/viewcontainer.h"

#include <KActionCollection>

#include <QAbstractItemView>
#include <QAction>
#include <QClipboard>
#include <QColumnView>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QMimeData>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

// Selecting a file with the mouse and pressing Del / Ctrl+C / Ctrl+V must reach Scouter's
// actions in every view mode. Regression test: Del did nothing, and Ctrl+C fell through to
// the item view's own copy (file *name* as text), so pasting created a text file.
class ShortcutTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    MainWindow *m_window = nullptr;
    QUrl m_file;

    QAction *action(const char *name) const
    {
        QAction *a = m_window->actionCollection()->action(QString::fromLatin1(name));
        Q_ASSERT(a);
        return a;
    }

    // The visible item view (a column of the Columns view, the Gallery strip…) showing
    // file.txt, and that item's index in it.
    QPair<QAbstractItemView *, QModelIndex> findItem(const QString &name = QStringLiteral("file.txt")) const
    {
        QList<QAbstractItemView *> views = m_window->activeContainer()->findChildren<QAbstractItemView *>();
        views << m_window->activeContainer()->currentView();
        for (QAbstractItemView *v : std::as_const(views)) {
            // A QColumnView only hosts the column lists that receive the clicks.
            if (!v->isVisible() || !v->model() || qobject_cast<QColumnView *>(v)) {
                continue;
            }
            const QModelIndexList hits = v->model()->match(v->model()->index(0, 0, v->rootIndex()), Qt::DisplayRole, name, 1,
                                                           Qt::MatchExactly);
            if (!hits.isEmpty() && v->visualRect(hits.first()).isValid()) {
                return {v, hits.first()};
            }
        }
        return {};
    }

private Q_SLOTS:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setApplicationName(QStringLiteral("scouter")); // finds scouterui.rc
        QVERIFY(m_dir.isValid());
        for (const char *name : {"file.txt", "other.txt"}) {
            QFile f(m_dir.filePath(QString::fromLatin1(name)));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("hello");
        }
        m_file = QUrl::fromLocalFile(m_dir.filePath(QStringLiteral("file.txt")));
        QVERIFY(QDir(m_dir.path()).mkdir(QStringLiteral("sub")));

        m_window = new MainWindow({{{Launch::Pane{QUrl::fromLocalFile(m_dir.path()), {}}}}});
        m_window->resize(1100, 700);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window));
    }

    void cleanupTestCase()
    {
        delete m_window;
    }

    // Two actions on one key make Qt fire neither ("Ambiguous shortcut overload").
    void noDuplicateShortcuts()
    {
        QHash<QKeySequence, QString> owner;
        QStringList clashes;
        const auto actions = m_window->actionCollection()->actions();
        for (QAction *a : actions) {
            for (const QKeySequence &k : a->shortcuts()) {
                if (k.isEmpty()) {
                    continue;
                }
                if (owner.contains(k)) {
                    clashes << QStringLiteral("%1: %2 / %3").arg(k.toString(), owner.value(k), a->objectName());
                }
                owner.insert(k, a->objectName());
            }
        }
        QVERIFY2(clashes.isEmpty(), qPrintable(clashes.join(QLatin1String("; "))));
    }

    void keys_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("icons") << QStringLiteral("view_icons");
        QTest::newRow("list") << QStringLiteral("view_list");
        QTest::newRow("columns") << QStringLiteral("view_columns");
        QTest::newRow("gallery") << QStringLiteral("view_gallery");
    }

    void keys()
    {
        QFETCH(QString, mode);
        action(mode.toLatin1().constData())->trigger();
        ViewContainer *c = m_window->activeContainer();
        c->currentView()->clearSelection();

        QPair<QAbstractItemView *, QModelIndex> hit;
        QTRY_VERIFY((hit = findItem()).first);
        QAbstractItemView *view = hit.first;
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->visualRect(hit.second).center());
        QTRY_COMPARE(c->selectedItems().size(), 1);
        // Keys go where the real ones would: the focus widget after the click.
        QWidget *target = QApplication::focusWidget();
        QVERIFY(target && m_window->isAncestorOf(target));

        QVERIFY(action("edit_copy")->isEnabled());
        QVERIFY(action("move_to_trash")->isEnabled());

        QApplication::clipboard()->clear();
        QTest::keyClick(target, Qt::Key_C, Qt::ControlModifier);
        QTRY_VERIFY(QApplication::clipboard()->mimeData());
        QCOMPARE(QApplication::clipboard()->mimeData()->urls(), QList<QUrl>{m_file});

        QAction *trash = action("move_to_trash");
        QSignalSpy trashSpy(trash, &QAction::triggered);
        QObject::disconnect(trash, &QAction::triggered, m_window, nullptr);
        QTest::keyClick(target, Qt::Key_Delete);
        QCOMPARE(trashSpy.count(), 1);

        QVERIFY(action("edit_paste")->isEnabled());
        QAction *paste = action("edit_paste");
        QSignalSpy pasteSpy(paste, &QAction::triggered);
        QObject::disconnect(paste, &QAction::triggered, m_window, nullptr);
        QTest::keyClick(target, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(pasteSpy.count(), 1);
    }

    void slowClickRenames_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("icons") << QStringLiteral("view_icons");
        QTest::newRow("list") << QStringLiteral("view_list");
        QTest::newRow("columns") << QStringLiteral("view_columns");
    }

    // Click a file, wait, click its name again: inline rename. Clicking its icon instead
    // only keeps it selected.
    void slowClickRenames()
    {
        QFETCH(QString, mode);
        action(mode.toLatin1().constData())->trigger();
        ViewContainer *c = m_window->activeContainer();
        c->currentView()->clearSelection();

        QPair<QAbstractItemView *, QModelIndex> hit;
        QTRY_VERIFY((hit = findItem()).first);
        QAbstractItemView *view = hit.first;
        const QRect cell = view->visualRect(hit.second);
        auto *d = qobject_cast<FileItemDelegate *>(view->itemDelegateForIndex(hit.second));
        QVERIFY(d);
        QPoint onName, onIcon;
        for (int y = cell.top() + 1; y < cell.bottom(); y += 2) {
            for (int x = cell.left() + 1; x < cell.right(); x += 2) {
                const QPoint p(x, y);
                if (onName.isNull() && d->isOnName(cell, p)) onName = p;
                if (onIcon.isNull() && !d->isOnName(cell, p) && (y > cell.top() + 8 && x > cell.left() + 8)) onIcon = p;
            }
        }
        QVERIFY(!onName.isNull() && !onIcon.isNull());
        const auto openEditor = [view]() -> QLineEdit * {
            const auto edits = view->findChildren<QLineEdit *>();
            const auto it = std::find_if(edits.begin(), edits.end(), [](QLineEdit *e) { return e->isVisible(); });
            return it == edits.end() ? nullptr : *it;
        };
        const auto editorOpen = [&openEditor]() { return openEditor() != nullptr; };
        const int wait = QApplication::doubleClickInterval() + 150;

        // First click only selects (the file was not selected before).
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, onName);
        QTRY_COMPARE(c->selectedItems().size(), 1);
        QTest::qWait(wait);
        QVERIFY(!editorOpen());

        // Slow second click on the icon: no rename.
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, onIcon);
        QTest::qWait(wait + 100);
        QVERIFY(!editorOpen());

        // Slow second click on the name: rename.
        QTest::qWait(wait);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, onName);
        QLineEdit *editor = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((editor = openEditor()), wait + 1000);
        // Escape goes to the editor itself: on a real display the test window need not be
        // the active one, so QApplication::focusWidget() can be null.
        QTest::keyClick(editor, Qt::Key_Escape);
        QTRY_VERIFY(!editorOpen());
    }

    // A quick double click on a selected folder opens it; no rename starts afterwards.
    void doubleClickDoesNotRename()
    {
        action("view_icons")->trigger();
        ViewContainer *c = m_window->activeContainer();
        const QUrl dir = c->url();
        QPair<QAbstractItemView *, QModelIndex> hit;
        QTRY_VERIFY((hit = findItem(QStringLiteral("sub"))).first);
        QAbstractItemView *view = hit.first;
        const QRect cell = view->visualRect(hit.second);
        const QPoint onName(cell.center().x(), cell.bottom() - 6);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, onName);
        QTest::qWait(QApplication::doubleClickInterval() + 150);
        // Second click (on the selected name) + the double click event, as a real one.
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, onName);
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, onName);
        QTRY_VERIFY(c->url().path().endsWith(QLatin1String("/sub")));
        QTest::qWait(QApplication::doubleClickInterval() + 300);
        const auto edits = m_window->findChildren<QLineEdit *>();
        for (QLineEdit *e : edits) {
            QVERIFY2(!e->isVisible() || !qobject_cast<QAbstractItemView *>(e->parentWidget() ? e->parentWidget()->parentWidget() : nullptr),
                     "rename editor opened after a double click");
        }
        c->setUrl(dir);
    }

    // The toolbar's Up button (right of Back/Forward) opens the enclosing folder.
    void upButton()
    {
        ViewContainer *c = m_window->activeContainer();
        const QUrl dir = QUrl::fromLocalFile(m_dir.path());
        c->setUrl(QUrl::fromLocalFile(m_dir.filePath(QStringLiteral("sub"))));
        QTRY_VERIFY(c->url().path().endsWith(QLatin1String("/sub")));
        PillButton *up = nullptr;
        const auto buttons = m_window->findChildren<PillButton *>();
        for (PillButton *b : buttons) {
            if (b->action() == action("go_up")) {
                up = b;
            }
        }
        QVERIFY(up);
        QTRY_VERIFY(up->isEnabled());
        QTest::mouseClick(up, Qt::LeftButton);
        QTRY_VERIFY(c->url().matches(dir, QUrl::StripTrailingSlash));
    }
};

QTEST_MAIN(ShortcutTest)
#include "shortcuttest.moc"
