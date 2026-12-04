cmake_minimum_required(VERSION 3.16)

project(execbin VERSION 0.23.0 LANGUAGES CXX)

find_package(ECM REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})
set(CMAKE_AUTORCC ON)
set(QT_MAJOR_VERSION 6)

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)

find_package(Qt6 REQUIRED COMPONENTS Core Widgets Gui)

find_package(KF6WindowSystem REQUIRED)

# find_package(Qt6WaylandClient COMPONENTS Private)
# find_package(LayerShellQt REQUIRED)
# find_package(PlasmaWaylandProtocols REQUIRED)
# find_package(Wayland REQUIRED COMPONENTS Client)
#
# find_package(KF6Config REQUIRED)
# find_package(PlasmaQuick REQUIRED)

qt_standard_project_setup(REQUIRES 6.9)

qt_add_executable(execbin
    main.cpp

    executedlg.h executedlg.cpp executedlg.ui

    clickableqlabel.h clickableqlabel.cpp

    messagebox.h messagebox.cpp
    configdlg.h configdlg.cpp configdlg.ui

    shell32.qrc
    shortcutedit.h shortcutedit.cpp shortcutedit.ui

)

# if(Qt6_VERSION VERSION_GREATER_EQUAL "6.8.0")
#     set(private_code_option  "PRIVATE_CODE")
# endif()
# qt_generate_wayland_protocol_client_sources(execbin
#     PRIVATE_CODE
#     FILES
#         "${PLASMA_WAYLAND_PROTOCOLS_DIR}/plasma-shell.xml"
#         "${Wayland_DATADIR}/wayland.xml"
# )

target_link_libraries(execbin PRIVATE
    # Wayland::Client
    Qt6::Gui
    Qt6::Core
    Qt6::Widgets
    # Plasma::Plasma
    # Plasma::PlasmaQuick
    KF6::WindowSystem
)

include(GNUInstallDirs)
install(TARGETS execbin
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
