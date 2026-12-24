cmake_minimum_required(VERSION 3.21)
project(omari LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Concurrent Gui Network Qml Quick QuickControls2 DBus Test)
# NIfTI volumes usually arrive gzipped.
find_package(ZLIB REQUIRED)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB omari_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM omari_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(omari_core STATIC ${omari_sources})
target_include_directories(omari_core PUBLIC src)
target_link_libraries(omari_core PUBLIC
  Qt6::Core Qt6::Concurrent Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus
  ZLIB::ZLIB)
target_compile_options(omari_core PUBLIC -Wall -Wextra)

add_executable(omari src/main.cpp src/resources.qrc)
target_link_libraries(omari PRIVATE omari_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(omari_tests tests/omari_tests.cpp src/resources.qrc)
target_link_libraries(omari_tests PRIVATE omari_core Qt6::Test)
add_test(NAME omari_tests COMMAND omari_tests)
set_tests_properties(omari_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# Draws the pictures in docs/: `make -C build omari_demo`, then see tools/demo.cpp.
add_executable(omari_demo EXCLUDE_FROM_ALL tools/demo.cpp src/resources.qrc)
target_link_libraries(omari_demo PRIVATE omari_core Qt6::Test)
# Films a tour of the window: see tools/film.cpp.
# The film gives its window the keys without asking the desktop for them,
# which only Qt's own window-system interface can do.
find_package(Qt6 QUIET COMPONENTS GuiPrivate)
if(TARGET Qt6::GuiPrivate)
  add_executable(omari_film EXCLUDE_FROM_ALL tools/film.cpp src/resources.qrc)
  target_link_libraries(omari_film PRIVATE omari_core Qt6::Test Qt6::GuiPrivate)
endif()

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS omari RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/omari.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/omari.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES share/omari.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omari)
# The desktop learns of the file types once its databases are rebuilt. A
# package leaves that to pacman's hooks, which is when DESTDIR is set.
install(CODE "
  if(NOT DEFINED ENV{DESTDIR})
    set(data \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_DATADIR}\")
    find_program(update_mime update-mime-database)
    if(update_mime)
      execute_process(COMMAND \${update_mime} \${data}/mime)
    endif()
    find_program(update_desktop update-desktop-database)
    if(update_desktop)
      execute_process(COMMAND \${update_desktop} \${data}/applications)
    endif()
  endif()
")

# Saves a picture of every view, to look a change over: see tools/look.cpp.
add_executable(omari_look EXCLUDE_FROM_ALL tools/look.cpp src/resources.qrc)
target_link_libraries(omari_look PRIVATE omari_core Qt6::Test)
