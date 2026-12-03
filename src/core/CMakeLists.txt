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

if(APPLE)
    target_link_libraries(picture_viewer_core
        PUBLIC
            "-framework Foundation"
            "-framework CoreGraphics"
            "-framework QuickLookThumbnailing"
    )
endif()
