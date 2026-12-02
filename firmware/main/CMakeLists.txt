file(GLOB THEME_FONTS ${CMAKE_CURRENT_LIST_DIR}/../../ui/fonts/font_*_*.c)
idf_component_register(SRCS main.c ble.c debug.c ai.c tg.c gift.c ../../ui/face.c ../../ui/imu.c ../../ui/pip.c ../../ui/doodle.c ../../ui/pet.c ../../ui/shell.c ../../ui/apps.c ../../ui/voice.c ../../ui/profile.c
                            ../../ui/theme.c ../../ui/phone.c ../../ui/mic.c ../../ui/maze.c ../../ui/ai.c ../../ui/gift.c ../../ui/photos.c ${THEME_FONTS}
                       INCLUDE_DIRS ../../ui)
# The main component implicitly requires every component; asking for new ones by name would drop that. Link the AI
# stack's components explicitly so their headers and libraries arrive without narrowing the rest.
target_link_libraries(${COMPONENT_LIB} PRIVATE idf::esp_http_client idf::esp_wifi idf::esp_netif idf::esp_event idf::json idf::mbedtls)
# the face renderer: its per-pixel loop in IRAM (FACE_HOT); no errno from the little libm it still calls
set_source_files_properties(../../ui/face.c PROPERTIES COMPILE_OPTIONS "-fno-math-errno;-O2"
                            COMPILE_DEFINITIONS "FACE_HOT=__attribute__((section(\".iram1.face\")))")

# the owner's own extras, kept out of the public repo (private/ is gitignored): the AITU mark on the badge
if(EXISTS ${CMAKE_CURRENT_LIST_DIR}/../../private/photos.c AND NOT DEFINED ENV{KEYPET_PUBLIC})
    target_sources(${COMPONENT_LIB} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../private/photos.c)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE KEYPET_PHOTOS)
endif()

if(EXISTS ${CMAKE_CURRENT_LIST_DIR}/../../private/aitu_mark.c AND NOT DEFINED ENV{KEYPET_PUBLIC}) # the release is built without it
    target_sources(${COMPONENT_LIB} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../private/aitu_mark.c)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE KEYPET_AITU)
endif()
