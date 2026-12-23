# A basic installer setup.
#
# This cmake file introduces these targets
#  shortcircuit-products:      moves all the built assets to a well named directory
#  shortcircuit-installer:   depends on shortcircuit-products, builds an installer
#  shortcircuit-installer-package:   windows only, packages what is already staged
#
# Right now shortcircuit-installer builds just the crudest zip file but this is the target
# on which we will hang the proper installers later

set(SCXT_PRODUCT_DIR ${CMAKE_BINARY_DIR}/shortcircuit-products)
file(MAKE_DIRECTORY ${SCXT_PRODUCT_DIR})

add_custom_target(shortcircuit-products ALL)
add_custom_target(shortcircuit-installer)

function(shortcircuit_package format suffix)
    if (TARGET scxt_clapfirst_all)
        get_target_property(output_dir scxt_clapfirst_all ARTEFACT_DIRECTORY)

        if (TARGET scxt_clapfirst_${format})
            get_target_property(output_name scxt_clapfirst_${format} LIBRARY_OUTPUT_NAME)
            if( ${output_name} STREQUAL "output_name-NOTFOUND")
                get_target_property(output_name scxt_clapfirst_${format} OUTPUT_NAME)
            endif()

            add_dependencies(shortcircuit-products scxt_clapfirst_${format})

            set(isdir 0)
            if (APPLE)
                set(isdir 1)
                set(target_to_root "../../..")
            else()
                if ("${suffix}" STREQUAL ".vst3")
                    set(isdir 1)
                    set(target_to_root "../../..")
                endif()
            endif()

            message(STATUS "Adding scxt_clapfirst_${format} to installer from '${output_name}${suffix}'")

            if (${isdir} EQUAL 1)
                add_custom_command(
                        TARGET shortcircuit-products
                        POST_BUILD
                        USES_TERMINAL
                        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
                        COMMAND echo "Installing directory '${output_dir}/${output_name}${suffix}' to ${SCXT_PRODUCT_DIR}"
                        COMMAND ${CMAKE_COMMAND} -E copy_directory "$<TARGET_FILE_DIR:scxt_clapfirst_${format}>/${target_to_root}/${output_name}${suffix}" "${SCXT_PRODUCT_DIR}/${output_name}${suffix}"
                )
            else()
                add_custom_command(
                        TARGET shortcircuit-products
                        POST_BUILD
                        USES_TERMINAL
                        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
                        COMMAND echo "Installing file '${output_dir}/${output_name}${suffix}' to ${SCXT_PRODUCT_DIR}"
                        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:scxt_clapfirst_${format}>" "${SCXT_PRODUCT_DIR}/"

                )
            endif()
        endif()
    endif()
endfunction()

shortcircuit_package(vst3 ".vst3")
shortcircuit_package(auv2 ".component")
shortcircuit_package(clap ".clap")
if (APPLE)
    shortcircuit_package(standalone ".app")
elseif (UNIX)
    shortcircuit_package(standalone "")
else()
    shortcircuit_package(standalone ".exe")
endif()

add_dependencies(shortcircuit-installer shortcircuit-products)

set(SCXT_PACKAGE_TARGETS shortcircuit-installer)
if (WIN32)
    # shortcircuit-installer restages, which would overwrite the files ci has signed
    add_custom_target(shortcircuit-installer-package)
    list(APPEND SCXT_PACKAGE_TARGETS shortcircuit-installer-package)
endif ()

foreach (PKG ${SCXT_PACKAGE_TARGETS})
    add_custom_command(
            TARGET ${PKG}
            POST_BUILD
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
            COMMAND echo "Installing LICENSE and so forth to ${SCXT_PRODUCT_DIR}"
            COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/resources/LICENSE.agpl3 ${SCXT_PRODUCT_DIR}/LICENSE
            # COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/Installer/ZipReadme.txt ${SCXT_PRODUCT_DIR}/Readme.txt
    )
endforeach ()

find_package(Git)

if (Git_FOUND)
    execute_process(
            # plain --short grows with clone depth and repo size
            COMMAND ${GIT_EXECUTABLE} rev-parse --short=7 HEAD
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
            OUTPUT_VARIABLE VERSION_CHUNK
            OUTPUT_STRIP_TRAILING_WHITESPACE
    )
else ()
    set(VERSION_CHUNK "unknownhash")
endif ()

string(TIMESTAMP SCXT_DATE "%Y-%m-%d")
# a v-tag build is named for its release; nightlies keep the date-hash the website links to
if ("${GIT_IMPLIED_DISPLAY_VERSION}" MATCHES "^v([0-9].*)$")
    set(SCXT_INSTALLER_VERSION "${CMAKE_MATCH_1}")
else ()
    set(SCXT_INSTALLER_VERSION "${SCXT_DATE}-${VERSION_CHUNK}")
endif ()
message(STATUS "Installer version is ${SCXT_INSTALLER_VERSION}")
if (WIN32)
    if ("${CMAKE_GENERATOR_PLATFORM}" STREQUAL "arm64ec")
        set(SCXT_ZIP shortcircuit-xt-win${BITS}-${CMAKE_GENERATOR_PLATFORM}-${SCXT_INSTALLER_VERSION}.zip)
    else()
        set(SCXT_ZIP shortcircuit-xt-win${BITS}-${SCXT_INSTALLER_VERSION}.zip)
    endif()
else ()
    set(SCXT_ZIP shortcircuit-xt-linux${SCXT_EXTRA_INSTALLER_NAME}-${SCXT_INSTALLER_VERSION}.zip)
endif ()
message(STATUS "Installer ZIP is ${SCXT_ZIP}")

if (APPLE)
    message(STATUS "Configuring for Mac installer.")
    add_custom_command(
            TARGET shortcircuit-installer
            POST_BUILD
            WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
            COMMAND ${CMAKE_COMMAND} -E make_directory installer
            COMMAND ${CMAKE_SOURCE_DIR}/libs/sst/sst-plugininfra/scripts/installer_mac/make_installer.sh "Shortcircuit XT" ${CMAKE_BINARY_DIR}/shortcircuit-products ${CMAKE_SOURCE_DIR}/resources/installer_mac ${CMAKE_BINARY_DIR}/installer "${SCXT_INSTALLER_VERSION}"
    )
elseif (WIN32)
    message(STATUS "Configuring for Windows installer")
    foreach (PKG ${SCXT_PACKAGE_TARGETS})
        add_custom_command(
                TARGET ${PKG}
                POST_BUILD
                WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
                COMMAND ${CMAKE_COMMAND} -E make_directory installer
                COMMAND 7z a -r installer/${SCXT_ZIP} ${SCXT_PRODUCT_DIR}/
                COMMAND ${CMAKE_COMMAND} -E echo "ZIP Installer in: installer/${SCXT_ZIP}")
        if(TARGET innosetup::compiler)
            if ("${CMAKE_GENERATOR_PLATFORM}" STREQUAL "arm64ec")
                message(STATUS "Zip only for now on arm64ec")
            else()
                # a release version has dots, so only drop the .zip
                cmake_path(REMOVE_EXTENSION SCXT_ZIP LAST_ONLY OUTPUT_VARIABLE SCXT_INSTALLER)
                add_custom_command(
                    TARGET ${PKG}
                    POST_BUILD
                    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
                    COMMAND ${CMAKE_COMMAND} -E make_directory installer
                    COMMAND innosetup::compiler
                    /O"${CMAKE_BINARY_DIR}/installer" /F"${SCXT_INSTALLER}"
                    /DName="Shortcircuit XT" /DNameCondensed="Shortcircuit XT" /DVersion="${SCXT_INSTALLER_VERSION}"
                    /DID="8BDBC849-F102-44A0-9BFA-B28556BDE40B"
                    /DCLAP /DVST3 /DSA
                    /DIcon="${CMAKE_SOURCE_DIR}/resources/images/scxt.ico"
                    /DBanner="${CMAKE_SOURCE_DIR}/resources/images/SCBanner.png"
                    /DArch=$<TARGET_PROPERTY:innosetup::compiler,ARCH_ID>
                    /DLicense="${CMAKE_SOURCE_DIR}/resources/LICENSE.agpl3"
                    /DStagedAssets="${SCXT_PRODUCT_DIR}"
                    "$<TARGET_PROPERTY:innosetup::compiler,INSTALL_SCRIPT>"
            )
            endif()
        else()
            message(STATUS "Inno Setup Compiler not found!")
        endif()
    endforeach ()
else ()
    message(STATUS "Basic installer: Target is installer/${SCXT_ZIP}")
    add_custom_command(
            TARGET shortcircuit-installer
            POST_BUILD
            WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
            COMMAND ${CMAKE_COMMAND} -E make_directory installer
            COMMAND ${CMAKE_COMMAND} -E tar cvf installer/${SCXT_ZIP} --format=zip ${SCXT_PRODUCT_DIR}/
            COMMAND ${CMAKE_COMMAND} -E echo "Installer in: installer/${SCXT_ZIP}")

    # non-debian hosts still get the zip
    find_program(SCXT_DPKG_DEB dpkg-deb)
    if (SCXT_DPKG_DEB)
        set(SCXT_DEB shortcircuit-xt-linux${SCXT_EXTRA_INSTALLER_NAME}-${SCXT_INSTALLER_VERSION}.deb)
        # a v tag is a release; make_deb.sh turns anything else into a nightly version
        if ("${GIT_IMPLIED_DISPLAY_VERSION}" MATCHES "^v[0-9]")
            set(SCXT_DEB_VERSION "${GIT_IMPLIED_DISPLAY_VERSION}")
        else ()
            set(SCXT_DEB_VERSION "${SCXT_INSTALLER_VERSION}")
        endif ()
        message(STATUS "Debian package: Target is installer/${SCXT_DEB}")
        add_custom_command(
                TARGET shortcircuit-installer
                POST_BUILD
                USES_TERMINAL
                WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
                COMMAND ${CMAKE_COMMAND} -E make_directory installer
                COMMAND ${CMAKE_COMMAND} -E env DEB_BASE_VERSION=${CMAKE_PROJECT_VERSION_MAJOR}.${CMAKE_PROJECT_VERSION_MINOR}.${CMAKE_PROJECT_VERSION_PATCH}
                    ${CMAKE_SOURCE_DIR}/scripts/installer_linux/make_deb.sh ${SCXT_PRODUCT_DIR} ${CMAKE_SOURCE_DIR} ${CMAKE_BINARY_DIR}/installer/${SCXT_DEB} "${SCXT_DEB_VERSION}"
                COMMAND ${CMAKE_COMMAND} -E echo "Debian package in: installer/${SCXT_DEB}")
    endif ()
endif ()
