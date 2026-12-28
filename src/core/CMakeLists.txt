set(CORE_SOURCES
    Collation.hpp
    ImageInfo.hpp
    ImageFormats.hpp
    ImageMetadataReader.hpp
    ImageMetadataReader.cpp
    ImageCatalog.hpp
    ImageCatalog.cpp
    FolderNavigator.hpp
    FolderNavigator.cpp
    CompanionFinder.hpp
    CompanionFinder.cpp
    FileNaming.hpp
    FileNaming.cpp
    ContentState.hpp
    ContentState.cpp
    BulkDirectoryLister.hpp
    BulkDirectoryLister.cpp
    DiagLog.hpp
    ExifThumbnail.hpp
    ExifThumbnail.cpp
    DiagLog.cpp
    PdfHandler.hpp
    PdfHandler.cpp
    TextDocument.hpp
    TextDocument.cpp
    MailMessage.hpp
    MailMessage_eml.cpp
    MailMessage_msg.cpp
    CloudFile.hpp
    CloudFile.cpp
    SafeImage.hpp
    SafeImage.cpp
)

list(APPEND CORE_SOURCES SystemThumbnail.hpp)
if(APPLE)
    list(APPEND CORE_SOURCES SystemThumbnail_mac.mm)
    set_source_files_properties(SystemThumbnail_mac.mm PROPERTIES
        COMPILE_FLAGS "-x objective-c++"
    )
endif()

if(WIN32)
    list(APPEND CORE_SOURCES HeifImagePlugin_win.cpp)
endif()

add_library(picture_viewer_core STATIC ${CORE_SOURCES})
target_include_directories(picture_viewer_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)
target_link_libraries(picture_viewer_core
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Pdf
)

if(WIN32)
    target_link_libraries(picture_viewer_core PUBLIC ole32 windowscodecs)
endif()

# České překlady textů samotného Qt (standardní tlačítka, dialogy). Vložené do
# programu jsou na všech platformách i v testech na stejném místě: :/i18n/*.qm
set(qt_translations)
foreach(name qtbase_cs qtmultimedia_cs)
    set(file "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_TRANSLATIONS}/${name}.qm")
    if(EXISTS "${file}")
        set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${name}.qm")
        list(APPEND qt_translations "${file}")
    else()
        message(WARNING "Qt translation not found, standard texts stay in English: ${file}")
    endif()
endforeach()
if(qt_translations)
    qt_add_resources(picture_viewer_core qt_translations PREFIX "/i18n" FILES ${qt_translations})
endif()

if(APPLE)
    target_link_libraries(picture_viewer_core
        PUBLIC
            "-framework Foundation"
            "-framework CoreGraphics"
            "-framework QuickLookThumbnailing"
    )
endif()
