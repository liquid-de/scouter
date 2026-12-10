find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Test)
include(ECMAddTests)

ecm_add_test(rclonemanagertest.cpp ../src/sidebar/rclonemanager.cpp
    TEST_NAME rclonemanagertest
    LINK_LIBRARIES Qt6::Test KF6::ConfigCore KF6::I18n)
target_include_directories(rclonemanagertest PRIVATE ${CMAKE_SOURCE_DIR}/src)

ecm_add_test(dragstarttest.cpp
    ../src/view/fileviews.cpp ../src/view/fileitemdelegate.cpp ../src/view/sortfilterproxy.cpp
    ../src/ops/tags.cpp ../src/theme/theme.cpp ../src/theme/icons.cpp
    TEST_NAME dragstarttest
    LINK_LIBRARIES Qt6::Test Qt6::Widgets KF6::KIOCore KF6::KIOWidgets KF6::KIOGui KF6::KIOFileWidgets KF6::ItemViews
        KF6::FileMetaData KF6::ConfigCore KF6::I18n KF6::IconThemes KF6::ColorScheme)
target_include_directories(dragstarttest PRIVATE ${CMAKE_SOURCE_DIR}/src)

ecm_add_test(launchtest.cpp ../src/launch.cpp
    TEST_NAME launchtest
    LINK_LIBRARIES Qt6::Test)
target_include_directories(launchtest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# A real MainWindow (offscreen): menu-only actions' shortcuts work with the menubar hidden.
ecm_add_test(shortcuttest.cpp
    TEST_NAME shortcuttest
    LINK_LIBRARIES Qt6::Test scouter_core)
set_tests_properties(shortcuttest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
