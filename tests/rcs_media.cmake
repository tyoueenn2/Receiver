set(image "${CMAKE_CURRENT_BINARY_DIR}/rcs image.png")
set(video "${CMAKE_CURRENT_BINARY_DIR}/rcs video.mkv")
execute_process(COMMAND "${FFMPEG}" -y -loglevel error -f lavfi -i testsrc=size=96x64:rate=10:duration=1
                -frames:v 1 "${image}" -c:v ffv1 "${video}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${TEST}" "${image}" "${video}" COMMAND_ERROR_IS_FATAL ANY)
