# Slang's make-style depfile names the header. The primary output of this
# rule is the completion stamp. Leave escaped paths and includes untouched.
get_filename_component(symbol "${BASE}" NAME)
file(READ "${BASE}.d" deps)
string(REPLACE "${symbol}.h:" "${symbol}.stamp:" deps "${deps}")
if(NOT deps MATCHES "${symbol}\\.stamp:")
    message(FATAL_ERROR "Unexpected Slang dependency file for ${symbol}")
endif()
file(WRITE "${BASE}.d" "${deps}")
file(SHA256 "${BASE}.h" header)
file(SHA256 "${BASE}.d" includes)
file(WRITE "${BASE}.stamp.tmp" "${header}:${includes}")
file(RENAME "${BASE}.stamp.tmp" "${BASE}.stamp")
