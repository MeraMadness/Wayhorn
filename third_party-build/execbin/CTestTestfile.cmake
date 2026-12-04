# CMake generated Testfile for 
# Source directory: /home/mera/Projects/vista_Shell/third_party-src/execbin
# Build directory: /home/mera/Projects/vista_Shell/third_party-build/execbin
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test(appstreamtest "/usr/bin/cmake" "-DAPPSTREAMCLI=/usr/bin/appstreamcli" "-DINSTALL_FILES=/home/mera/Projects/vista_Shell/third_party-build/execbin/install_manifest.txt" "-P" "/usr/share/ECM/kde-modules/appstreamtest.cmake")
set_tests_properties(appstreamtest PROPERTIES  _BACKTRACE_TRIPLES "/usr/share/ECM/kde-modules/KDECMakeSettings.cmake;177;add_test;/usr/share/ECM/kde-modules/KDECMakeSettings.cmake;197;appstreamtest;/usr/share/ECM/kde-modules/KDECMakeSettings.cmake;0;;/home/mera/Projects/vista_Shell/third_party-src/execbin/CMakeLists.txt;11;include;/home/mera/Projects/vista_Shell/third_party-src/execbin/CMakeLists.txt;0;")
