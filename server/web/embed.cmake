# Builds the web panel's page into the server (server/src/web.c): each file in FILES (in this
# folder) becomes a byte array web_<name>[] and its length web_<name>_len in OUT.
#   cmake -DOUT=web_assets.c -DDIR=server/web -DFILES=index.html,app.js,app.css -P embed.cmake
file(WRITE ${OUT}.tmp "/* Made by server/web/embed.cmake from server/web: do not edit. */\n#include <stddef.h>\n")
string(REPLACE "," ";" FILES "${FILES}")
foreach(f ${FILES})
    string(MAKE_C_IDENTIFIER "web_${f}" id)
    file(READ ${DIR}/${f} hex HEX)
    string(LENGTH "${hex}" n)
    math(EXPR n "${n} / 2")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
    string(REGEX REPLACE "(0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,)" "\\1\n" bytes "${bytes}")
    file(APPEND ${OUT}.tmp "const unsigned char ${id}[] = {\n${bytes}0x00};\nconst size_t ${id}_len = ${n};\n")
endforeach()
file(RENAME ${OUT}.tmp ${OUT})
