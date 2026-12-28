# The offline kit: every file the builds download, each pinned by SHA-256.
#
# A build takes each file from the KIT FOLDER first: PSP2I_DEPS (a CMake variable or an
# environment variable; a relative path is taken from the repository's top folder), else
# deps/ in the repository's top folder. A file there is used only when its SHA-256 is the
# one pinned below. A file that is missing (or wrong) is downloaded INTO the kit folder and
# checked, so the first build with internet fills the kit by itself: keep that folder (or
# copy it to another PC) and later builds need no internet. PSP2I_OFFLINE=ON (variable or
# environment) never downloads. Without a file the build goes on as before without it
# (no SDL3: no controllers or SDL sound; no FFmpeg files: silent music and black movies;
# no webview: "open website" uses the default browser)
# and says which file to put where.
# Linux builds never download (PSP2I_ALLOW_DOWNLOAD=ON lets one build do it), and the kit folder
# given by the environment is remembered in the build folder.
#
# Make or check the whole kit in one go (any system; nothing is built):
#   cmake -P port/cmake/Deps.cmake                 fill the kit for this system's builds
#   cmake -DALL=ON -P port/cmake/Deps.cmake        ... for every system's builds
#   cmake -DCHECK=ON -P port/cmake/Deps.cmake      check what is there, download nothing
#   cmake -DNAME=<kit file> -P port/cmake/Deps.cmake   one file
# It also writes README.txt in the kit folder: every file, its SHA-256 and where it comes from.
#
# To move to another version of a dependency, change its lines here (kit file name,
# SHA-256, URL) and the code that uses it. Not in the kit: the system build tools (Visual
# Studio, CMake) -- see docs/BUILDING.md, "Building without internet".

get_filename_component(_PSP2I_DEPS_TOP "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

set(PSP2I_SDL3_VERSION 3.4.22)                                  # Windows: SDL3.dll; Linux: built from its source (cmake/FetchSDL3.cmake)
set(PSP2I_FFMPEG_KIT_TAG n5.1.4)                                # every system: FFmpeg's ATRAC and H.264 decoder files (psp2i_atrac/)
set(PSP2I_WEBVIEW_VERSION 0.12.0)                               # Windows: webview (cmake/FetchWebView.cmake)
set(PSP2I_WEBVIEW2_VERSION 1.0.2903.40)                         # Windows: the WebView2 SDK header (cmake/FetchWebView.cmake)
set(PSP2I_ZIG_VERSION 0.17.1)                                   # Windows setup: the Zig kit it carries and builds with (installer/build_tools.cmake); Linux: the Zig build (cmake/zig-linux-toolchain.cmake)
set(PSP2I_NINJA_VERSION 1.12.1)                                 # Windows setup: Ninja for its Zig build (installer/build_tools.cmake)

# Groups: win = the Windows game build (build_port.bat, build_prod.bat, build_setup_exe.bat);
# linux = the Linux game build; any = every CMake build of the game.
# Entries: "group|kit file|SHA-256|URL".
set(PSP2I_DEPS_MANIFEST
    "win|SDL3-${PSP2I_SDL3_VERSION}-win32-x64.zip|274a51d063f1e66dc4a529af80e52e5f9de382be3f045b84f0560d76b277f417|https://github.com/libsdl-org/SDL/releases/download/release-${PSP2I_SDL3_VERSION}/SDL3-${PSP2I_SDL3_VERSION}-win32-x64.zip"
    "win|webview-${PSP2I_WEBVIEW_VERSION}.tar.gz|e2c8d0bed3fcd13e624074448b7d3b1d0b0d03546a15839f17ee0013f2cba1db|https://github.com/webview/webview/archive/refs/tags/${PSP2I_WEBVIEW_VERSION}.tar.gz"
    "win|Microsoft.Web.WebView2.${PSP2I_WEBVIEW2_VERSION}.nupkg|ef128016dd1e51c59178c827ed5b8aa3322c57afa8675d930f8109505542ad74|https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/${PSP2I_WEBVIEW2_VERSION}"
    "win|zig-x86_64-windows-${PSP2I_ZIG_VERSION}.zip|b03f477a1943673e02aca0f570e8030dffd536ce1f45cbc4d3326ec31159562e|https://ziglang.org/download/${PSP2I_ZIG_VERSION}/zig-x86_64-windows-${PSP2I_ZIG_VERSION}.zip"
    "win|ninja-${PSP2I_NINJA_VERSION}-win.zip|f550fec705b6d6ff58f2db3c374c2277a37691678d6aba463adcbb129108467a|https://github.com/ninja-build/ninja/releases/download/v${PSP2I_NINJA_VERSION}/ninja-win.zip"
    "linux|SDL3-${PSP2I_SDL3_VERSION}.tar.gz|60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427|https://github.com/libsdl-org/SDL/releases/download/release-${PSP2I_SDL3_VERSION}/SDL3-${PSP2I_SDL3_VERSION}.tar.gz"
    "linux|zig-x86_64-linux-${PSP2I_ZIG_VERSION}.tar.xz|3581863e3cbcfd0fce0efc682ce7e9e93da96668a977791d356a26d2a7e9b17a|https://ziglang.org/download/${PSP2I_ZIG_VERSION}/zig-x86_64-linux-${PSP2I_ZIG_VERSION}.tar.xz"
)

# FFmpeg's ATRAC3/ATRAC3plus and H.264 decoder files (LGPL-2.1+) that psp2i_atrac/ builds into
# its own DLL, every system: kit folder ffmpeg-<tag>/, FFmpeg's own paths inside it. They must be the
# files of the tag psp2i_atrac/CMakeLists.txt names (PSP2I_FFMPEG_TAG); port/CMakeLists.txt
# hands them to it (PSP2I_FFMPEG_DIR), so it downloads nothing itself.
set(PSP2I_FFMPEG_KIT "ffmpeg-${PSP2I_FFMPEG_KIT_TAG}")
set(_ff_url "https://raw.githubusercontent.com/FFmpeg/FFmpeg/${PSP2I_FFMPEG_KIT_TAG}")
set(PSP2I_FFMPEG_FILES)
set(_l
    libavcodec/atrac.c            39e9aa98d9558b24e435fe96c7125a8f6fb7c95a9f5447884047101b1d09b956
    libavcodec/atrac.h            92a1c929473bccda38454d3c145f679c82ee1ac7ee010841c0a88a54469c850c
    libavcodec/atrac3.c           20b7e4cc3c127391033b90413a6f8e4080aac27d889917d9015a91108fcb10b3
    libavcodec/atrac3data.h       ece16bc0784f2e4a5885e477f3def76270b2274efb1774740cc43856a47f9e82
    libavcodec/atrac3plus.c       eabb592407fccc475bba4db79112d04da1e074ef2c1ed35c4d1568221f76d681
    libavcodec/atrac3plus.h       9cedbfb13727c7b6050408aaecb7f04aa7d28ef41cfb29d7e506bbc3ad6fc0dd
    libavcodec/atrac3plus_data.h  4d4b01fe20383ae4339809f5a68d43e7f3278706ad705e80e6e405545cad4045
    libavcodec/atrac3plusdec.c    e87f4d0a559e2d5a8502bcc85ab0d266eb8a945b2a531051dc6d937d0320c915
    libavcodec/atrac3plusdsp.c    96f361aec8d900c6b337c36c2f857e0e6a07a5924b015942076af09430cd5186
    libavcodec/get_bits.h         70da643a8cc9be9534933f347d40186d929faa1746c121b26ff849cb943c47ad
    libavcodec/vlc.c              8b739efaa043853b94c2536d7d05a86bc0ef0cb8cc2b245313c77805f8e6d2ac
    libavcodec/vlc.h              2109deecd799ca3747abb9b7ece905447f8dc32f9c894e516514847dc315c385
    libavcodec/mathops.h          37d25cbcc53aa39193c71bb6e32b200fad084f47f1ca8b2976b6fb0b365abede
    libavcodec/bytestream.h       df4d5322def1da52d1ae586a68ec4f24ea91c8abadd29adafc7abd8483e6138d
    libavcodec/fft.h              ce47df487ed79ea8d97191d228a10fdc8b8e1156acb671262ce2d8f67907404a
    libavcodec/fft-internal.h     ed037682e693ff02f9b6b218099453f2559a274e9e52e73f45fa01ad335f7d0a
    libavcodec/fft_template.c     4524c52117f8d96b1652b1d41795049b36346436a32995a5742849eca1fecd37
    libavcodec/fft_float.c        ee3de64a9099c11f5b504db4a2d7a3cbbd2e9aeff8ec889eff44f36dfead8422
    libavcodec/fft_init_table.c   3a0b71ba81a2465914eeb0e91fca2abec6e780247ca16461c4ab5d12c38651de
    libavcodec/fft_table.h        9816802db26b5ce796ef0a457ea447daf8a2e1672292d9c9bb36292413955d70
    libavcodec/mdct_template.c    7ab2d94a806fe7247628bbdaa42af411b725a3988683fb3cacc54145e463edba
    libavcodec/mdct_float.c       8818affe53abf5cbba0c941b1228a23c5e1154d824b753a13ff6362673d14a4d
    libavcodec/sinewin.h          b486c555871a4d098500ed0f389dff5f5cb07c17df8c70c8c155b5bd3f15f5f9
    libavcodec/sinewin_tablegen.h a2defd94fb60f2c6b838e51219afedf6a0991f393fccae6dd9d205a60b5c78de
    libavcodec/sinewin.c          515494ac041df33d492da0ed3e0cd99d7953db608106141c33a3f46bf44c6101
    libavcodec/avfft.h            a0918d3d682f40bd65bbdc60ad0cdca08675a0067cd3e92581342b045fb0cc78
    libavutil/float_dsp.c         16ca498e74886a9fd4c74c0c9513890f5eb593dacc37ff880fe7db29b79605fe
    libavutil/float_dsp.h         9d69f6dc6d186dd124228398cb7dd7facb4aa2856c6b4e6cdb9fbdd1121510d1
    libavutil/intreadwrite.h      61f5c70a02b95624756cc191c0c9d1c232219d37c051b4f33d662dfd33233958
    libavutil/bswap.h             7d6432122fcb3a261f037a4323738301a5a6b50ebe80940749a9c9704a56bc3c
    libavutil/qsort.h             dd90277c1afd4aaaadabecc3524e417829fcab5324a2149a338f5eb5eda0754c
    libavutil/reverse.h           7021f8d31b74233859d159ef8108ebe19d2e5e30c2025a728f23009e3233cc9e
    libavutil/reverse.c           1e7908e98aab981c801d6b016a1417d505c998ec8e91a8e1bace6b44a8813c85
    libavcodec/h264dec.c                  c1c08c284cf0300c68b647fc4762b0977b98f6a91f40151a9ce668b75319ec10
    libavcodec/h264_cabac.c               c9f735f1f9497c162aa1621df6234f90a6a3f978bb015c607a4585ff30188f48
    libavcodec/h264_cavlc.c               b758c6e166c93f4cc2da266bb6558290b943714c42f54f664a1ba048834a4f54
    libavcodec/h264_direct.c              ab59a1fb9d01870786c3159f63f206c4013f542a12c7973a7565aa4bf7bdc437
    libavcodec/h264_loopfilter.c          21cf4e320b8c11c22c42e594450b57d8ca9cddece5ab7884013b16f167e8a561
    libavcodec/h264_mb.c                  979501876314f21049405938dee058f187c58a9603f192ddaca88673e0a599d5
    libavcodec/h264_picture.c             42a3e960d989605625c15c48f3b982458513a250d5cbe797d926d68ba6357fe0
    libavcodec/h264_refs.c                a82a571719f4d9cc8cfd446f6ef17f72c8b62b529902d08cffb6388112bed81a
    libavcodec/h264_sei.c                 09cf9560674c935772db5bde24adb867b31c7f9dbb02225d781b05608f6c9be8
    libavcodec/h264_slice.c               3766fbd5f19dd9edd8310312d9a315bd098462d9e7e5cc1bf81335913fe46d85
    libavcodec/h264data.c                 04731d87e1a6a208c8746e36136c96e216dc12cd4fc665655ca35dc02ff54da3
    libavcodec/h274.c                     3cda237b1d022c12b8eedebaeabac91b2d88f430ca485e47f3c0da0765936e17
    libavcodec/atsc_a53.c                 0ca0d55dc65820113d9cd64d40ed915b86e1ce5d154d41bbcdeac327c09c5fec
    libavcodec/cabac.c                    2071685aebb034f27df24f950526bf5de883797331327a1c8deea5d5b203ff89
    libavcodec/golomb.c                   a1f6de0e9efe4d61da17110ce9bd39eacb1e341a1d59b00e3e4348c3ce34abb7
    libavcodec/h264chroma.c               6c14d336846dd8331b503598fd17fe3e770fffed8537d397371aa65cd7a0f2d5
    libavcodec/h264dsp.c                  1ac7cb9bf7188c5226f7d0ab6aa4ca08f5706c3515356cc1c79f0dab52dc2c9a
    libavcodec/h264idct.c                 f9c2a5c05a821b8d2ff2c340028c72cf6235498c0643d3724e6c59f5cd9a1d84
    libavcodec/h264_parse.c               6c303637accaeaa38f103fdde5b8f6d9bd0cbcd08c7bd597abae876d7d4cb7f2
    libavcodec/h2645_parse.c              cc713cd31d7c5bf0f754d580db02bb3d0415956d4f5ac2263966cb743e65ad46
    libavcodec/h264_ps.c                  17085540edca11810911ffc3cf65e5290c5228e327bf75ab653bd5b20fe83ca5
    libavcodec/h264pred.c                 2b3a2224cf3ccf46f17f04f9ef02f59cfe74ce7d219ca22e05e3418856cc83b6
    libavcodec/h264qpel.c                 d93d677d34fab36a0398b153a423e530505c29bd38cb20326235aa2c921de203
    libavcodec/videodsp.c                 0c374afc9c7f4e432ab89700ceaead9f7d9b6fdbb5ab95b02c5983b02f619615
    libavcodec/startcode.c                170d02c37be28b9bdb2cfda5bb05a5d8df8dc0df775aef36324635a7c2328085
    libavcodec/mathtables.c               cdf78a201c6d3e7958104d60d23de0d914e3e216ac2af0655bb322abe89072d0
    libavcodec/profiles.c                 cf98eaaec0c6f57be5770fa285755dbe96c15e53545709620b515db22713073d
    libavutil/buffer.c                    77db9d77cbe8e5dc0b398447bff5d23814ec15b6f4489261c2630ecf72dd5fdd
    libavutil/imgutils.c                  c33b10638b3102fc7b73d7f97264a60a852a0745ea65a7dea6925658d2ee1b80
    libavutil/pixdesc.c                   ce49f47444f63ea67f49cd31971e7b4500679cef01814268e610dcb5e786bddb
    libavutil/rational.c                  f8d344ff41ed9ed6275b970de2b938d6ad47dcdf11b657dd79984677553886ca
    libavutil/stereo3d.c                  d314afbeca7f2169e7257583e69986208028a4df256d081aa8b33e5d1ea4af73
    libavutil/display.c                   f9819e1245080a9a63d3e27c7b97ce3e701562e8507e56435f7241bc20743f6d
    libavutil/film_grain_params.c         253f4de314d55896a496272cd164c60f4c36a92f8fa88d6061d8d484cb18dad8
    libavutil/video_enc_params.c          2bcfd9cc1fe4242c974323de359aa92487b8e7f83f1f155feb02dff813044086
    libavutil/log2_tab.c                  825d10534b8851fa86761b28b06bec0a854c264c23cbcc144f4086ce5992781c
    libavutil/error.c                     2adb8298a458534255c58d1347b542596e773754161f2633d690ab0e90d09e07
    libavutil/mathematics.c               0a5b24ebda477876b283f2d7cba57854e22c493011af270e3426e3dabfff51f5
    libavcodec/atsc_a53.h                 180e19aeff0ba00e06a12473b42678f1daf05b118fa4f31c6b81463b757648f7
    libavcodec/avcodec.h                  ffee1e7a426f507cce58d36ed3b24d51251dd15ecf3c196c4741b71561d5a21f
    libavcodec/bit_depth_template.c       6f7a2b7effab0e160bb3e23ff95d919f484d6fa9308869db1366720766a5f539
    libavcodec/cabac.h                    7a15d32fc3405bf51872eaa32e8dcc7e55ae1329464bf2a836554199d62a1711
    libavcodec/cabac_functions.h          4d5b876ca36562e1a5644a260191cbdd7ae7c8a8303f76a0a49c7237255d543d
    libavcodec/codec.h                    4a5ff7fe48c2eac11594536c546c7a54690c17ea0d97d8b8da004df31c552b77
    libavcodec/codec_desc.h               30027aa432ae4ec3c10805850c9ba6880cf78b0e6c7f4e9198f6844481f3338b
    libavcodec/codec_id.h                 1f58b7225dfcebd014ba162d57f78709a5eac10bf297870095fc4eaf31198d7b
    libavcodec/codec_internal.h           48c65a4a0bc5cbb5e5750ef1877cbd395dd15c61e65cdf8a701bee740e05b63a
    libavcodec/codec_par.h                2c1101ca01cdb5992498e409f17605412bc6f289f19bf69088f3dd946353734b
    libavcodec/defs.h                     593509cd7f9bf1b6e0c7e0ee48c5e4f68ea40451cc71f8899a1fbb27f375508d
    libavcodec/error_resilience.h         24351ece35ee4cac2fb3e0850aec3d00a9061429d60b88151dcbe381997939ca
    libavcodec/golomb.h                   fd534351b5a9c638e43e8d9a95c5139ca6dd75baa3fce115d7756ee56708ec00
    libavcodec/h264.h                     1b6a3724e55b2d5dac875bed666f9499ed33f404c14b37a560433bc34bde64c1
    libavcodec/h2645_parse.h              b4b90ab152dbb1197817b268c875181c060615a0b7c3e4aebd7f394eea31a7ba
    libavcodec/h264_mb_template.c         3b667d71c5fe827480405c345326e112a862dc15fbe8dd91dc6c77186150bea8
    libavcodec/h264_mc_template.c         c0dab5fc866215599de7f8e46766cbcfb4ba5ab8af8ef6dca9243d3ff285b4d9
    libavcodec/h264_mvpred.h              f8825f5e79b36179d6f456d55f63647b65390c6340740479a7a9d051b07570a6
    libavcodec/h264_parse.h               94183f879c57c55f84408e5d82e5bb2699744829caaf975a9d1e6c30e296f340
    libavcodec/h264_ps.h                  3fd4a8ec30d1901b937a86fd746bacbd378a5fb17360872fe6b36e0936903f9b
    libavcodec/h264_sei.h                 04ab20e2dd060de0ac33d3c3e3e926164e79cc7eeb3f0ad41d164d262d44af43
    libavcodec/h264addpx_template.c       5cad7f0c7afc7292511453f33d73ef6d47af0902b219b679057d9703826d1213
    libavcodec/h264chroma.h               b0bbf5a117e0db8364128df2d3a96dc576f2595861512095ce9d926fcae64bea
    libavcodec/h264chroma_template.c      4a56b8d82dba6fd1aa58556414892d2da42d436782889fe0e47c090f74610191
    libavcodec/h264data.h                 0dcc98f888ea949f2963af9ba915447b9b1e9ab09fe7d2d41cb657be4baf83be
    libavcodec/h264dec.h                  52b97420d7897c48fdea72b63103608d98a39639dbab85a0628591a25d9cfb8a
    libavcodec/h264dsp.h                  deca9fd38d1056255fd5f43f614369d6e085a5da9687685924fcce61bbe36318
    libavcodec/h264dsp_template.c         f4fee93f12b36ec9127c1f6f93b89faeb7461c1404a915f53a2c16dc9fc7c011
    libavcodec/h264idct.h                 0d942f1878677538da92950695f7d7bb9ae1c62dd223a41675ce7c9822c6217b
    libavcodec/h264idct_template.c        fcc648fde472967343950d6d52b31d6b51e702f912bcd47deeab541e99422926
    libavcodec/h264pred.h                 1e6201811e23de906ed2f940a03f2ba6a3bbe4850dadebea76147ce88912fab2
    libavcodec/h264pred_template.c        0321caaa70c32145c46c2359911660696198635c9625c18c80c2fbcfea5b8e6e
    libavcodec/h264qpel.h                 1b0db4eb363698e853020f5aa6e77c7a5d7287e631efd892c97925dd81e3ff54
    libavcodec/h264qpel_template.c        60eb59ac9bb5a954ea433b74b7cf235ed53373c8087634138d29cac2c61586ca
    libavcodec/h274.h                     2b815ddddfa8cc8d428fa77d8b6b88f19dc2daa7024c3d302787e8fabf53ab66
    libavcodec/hevc.h                     1cf1b143962315bfe27f173e3abf774c7930fca40d12e52e8354a00af1443643
    libavcodec/hpel_template.c            f8e36ec2aab6dc86c675007775f717af7bccca1680168ddd63d81208c7227a62
    libavcodec/hwaccels.h                 ba8f3b314028eb6381785bb5750e3525fba60510f4443df23d6d494d9d597e3c
    libavcodec/hwconfig.h                 315006fd6fabe94f4ca7a26a0fb0a00b7bc59237a49935578467eafe2f950947
    libavcodec/internal.h                 f3a38c32065c60a0025fc8f577cda6a252beae58b346ea4b2f7f9c45f4f8792e
    libavcodec/me_cmp.h                   7ed716395f77ce6bfeb4859b463926ba839bed5b91ee0b6dae923883cb6de3ab
    libavcodec/mpegutils.h                7c8cfb94e018e440a4e6a7cf9e9b93ae2a96f6ce4b62dc280c1a86943ea8ced8
    libavcodec/packet.h                   1a0035deaf5fddc9995069d43fc284688950ecc38b0412fb90550e4ac2819b0f
    libavcodec/pel_template.c             f4c25c4647379361b674bdd1bfe57387b46ac43305da587f33e65b2f93ab83c5
    libavcodec/pixels.h                   d803e529fce9aa7b401098f90cf0e4375d26ce903167cc164fdffa44020cbc2e
    libavcodec/profiles.h                 c2c5c6c10517ece69dab2ba59a1d134c5f12ce1d8d82ed577aefc07035df9e03
    libavcodec/qpeldsp.h                  a3902205126d676b57700dac88c58ab53ecaa518e0cc89280ddaf5fb17a48604
    libavcodec/rectangle.h                14465689bdf44299444dcc3a42f448a8e368e2b36545d621f93f6289deefd342
    libavcodec/rnd_avg.h                  f72b4128db5851fe62ab72acb9203ffa333b3fe5ef563ff787698b5f504e91b1
    libavcodec/sei.h                      985241041622d624b4706caf0b4d038a37a352eb4f369161bf0a7ec2ce8d2612
    libavcodec/startcode.h                5bd72b3e7bad7bdc6b70e590ca1855fd2f39844a5233ffbc289b0872cc387a81
    libavcodec/thread.h                   0a90924c69af692bf3cf8416b130986eb773a021321bad00c53fafb3eee7a81f
    libavcodec/threadframe.h              51238c1c38dd83ab8f37314a87710f678c3d2aac5a47a112f9533c1b2d386608
    libavcodec/version_major.h            019b38dc7a45621f16f7f4780f8e3c56df0714997f0fb82ad19228fa35f556a2
    libavcodec/videodsp.h                 6fe5f5095176d0b32bb69e92a88f070b100336ea05806184471663b0b50f1e4f
    libavcodec/videodsp_template.c        2e499290fc9ea4c5162cdf6f34d164ca2b2b4118fe5ca66005004b1b5be330c3
    libavutil/attributes.h                1f51258ba39861e08cbc8d407ec37a8d0fd28669aa7306c1365cb9c675fa1d76
    libavutil/avassert.h                  d4cc7f0396a27414d815c7cf2985b022cf54d6cde81418ad3a7705eebb7314ea
    libavutil/avstring.h                  34d277cbf6e5031150edcac9566a8925c79b1c79d36fd35503ba98c39163eb19
    libavutil/avutil.h                    7bbc57c1f813e88761a2ac06aef839fac21e326d195e346d7e9997d0e20de214
    libavutil/buffer.h                    f16742d574216434580573a2b09f56fc5b66b7dda1960d4f02ba59e3269ba548
    libavutil/buffer_internal.h           0cd37612f88b1889d23234a5739eda0cf4dcb22c23c82bc4bb023696fcf1b4ad
    libavutil/channel_layout.h            b08954d795998be73fa0b0f505c716d9af26b85b83b749fd87162913e8081f79
    libavutil/common.h                    0c61c8420a93c6337023398676e31376d65e9faeeaf15d624720d811260b8654
    libavutil/dict.h                      8a4bb859df93f536190be176a39705616189070858d9c479e958cd20b478060c
    libavutil/display.h                   398d76171fb01901581b6892463a111b90ea0819836d1c3fc10dda3a1ab6a0c0
    libavutil/error.h                     f90feec75a317e491618e06ce14d19218e5b0257c885155613b704002a9d5bda
    libavutil/film_grain_params.h         e1bda2934dce25cb0bb9fa6eaae230cd21aca79428905b66417f74fc8f0fa72a
    libavutil/frame.h                     535e24048951c34bc26d6b63332bae9f6208ee4f8d988967d81366cf59eb4764
    libavutil/hwcontext.h                 139d3e22e3cbd5c3efec2596854b2301bf935b8e7acfb4b39a53d49415b8e073
    libavutil/imgutils.h                  9941f9f4c6b7b8991c821d2d021e8f633c6cd81a70250b5d3e0a893abc2c1082
    libavutil/imgutils_internal.h         5a802569b1d673bb44593170be3ad1cd52c36b9f010906a2a3d62125645bc3b3
    libavutil/internal.h                  066d4026efc69aef3e2a9c007d76ffed3b25299ca9b5adb6dffb76dd4cb41b45
    libavutil/intfloat.h                  3a29e4eebc8c269cfd867b96de91d8231773d392c12a8820e46eaba96d2b4ca1
    libavutil/intmath.h                   905900f0d1f87ed265d2ff3db42fd9083212cd936f8d15bd384a2c4a03e46957
    libavutil/libm.h                      152e0a524cb4fa68831ddbe6ef1dc08e8a71cc87775d25f264a49eb991680da1
    libavutil/log.h                       8555ad5d41f5f2fa1c7dd0dc65f2145b0517c0a414654575aade8b3968e4c408
    libavutil/macros.h                    b63b3a268b096f0eed1e91b821714cff334e5dc5bb34365148704393ae15321e
    libavutil/mathematics.h               acc8d41bb9429b66c1d261380f3fdbf53959696a03cce34d516300379ebd46fa
    libavutil/mem.h                       50f3671f39dcc689be9a09cee87404cea8c1b0ba84dfd12a7974966fec4f1e42
    libavutil/mem_internal.h              9073ed11831da7aa3b9f14128ca96ccbc5479767b80a8ed742d73be7040c7f9d
    libavutil/opt.h                       4a1679c21453e4337cc7d377efaec6610340a59204c0b58fc102ab3a9da51a39
    libavutil/pixdesc.h                   22134e29de6b5ff0e9b44723ea49bde9f1bd8f1e338ef1d06ad4c2c13ece1213
    libavutil/pixfmt.h                    6ed348718483b0208e89a209391d01f844890d95fb733bcf656497f2c818624a
    libavutil/rational.h                  6efac8849324779e78f9a08f468a2bcb7d3386834539af4f7b13ce88d1e66f4d
    libavutil/samplefmt.h                 b63c69238d93f794d7d37e314ec8e8a995b4c78cb053bf4f9472e217a19f21b7
    libavutil/stereo3d.h                  1b841852957b05963deefaee454c5adef1a58e049bbca3cce4888dc3c09b7359
    libavutil/thread.h                    c4fdfa870a768d70c8f3c3f1c0052285586d6f0ccdacb65c9b95fafdf2359d9a
    libavutil/timecode.h                  afd0a634b1abcb282c694ae6c43f0412fe2ccb37fb3f08433af33779ea9e572e
    libavutil/timer.h                     251961d3cf7487a2688b98b2fc4997343abecee2e75c592a603bc4f9add6471d
    libavutil/version.h                   e474b6c9aa7bfaad9bbaa74d66ab582f244eefbefd2017fc5afbb8cf2887ebe7
    libavutil/video_enc_params.h          da9981247f7839abc4f0d117fe3bb547350cd2985dc17e3984d80258ebc73d60
    compat/atomics/win32/stdatomic.h      f77254af82b123c5a3c4f8fb698a53d3893f1d0a45c72e94d28925563cf544fd
    COPYING.LGPLv2.1              b634ab5640e258563c536e658cad87080553df6f34f62269a21d554844e58bfe)
while(_l)
    list(POP_FRONT _l _p _h)
    list(APPEND PSP2I_FFMPEG_FILES ${_p})
    list(APPEND PSP2I_DEPS_MANIFEST "any|${PSP2I_FFMPEG_KIT}/${_p}|${_h}|${_ff_url}/${_p}")
endwhile()

# psp2i_deps_dir(<out-var>): the kit folder's full path.
function(psp2i_deps_dir out)
    if(PSP2I_DEPS)
        set(d "${PSP2I_DEPS}")
    elseif(NOT "$ENV{PSP2I_DEPS}" STREQUAL "")
        set(d "$ENV{PSP2I_DEPS}")
        if(NOT CMAKE_HOST_WIN32 AND NOT CMAKE_SCRIPT_MODE_FILE)
            # Linux: kept for the build's later runs (a rebuild that configures again without the
            # environment variable would look in deps/ here, and found nothing there).
            set(PSP2I_DEPS "${d}" CACHE PATH "The offline kit folder (cmake/Deps.cmake)")
        endif()
    else()
        set(d "${_PSP2I_DEPS_TOP}/deps")
    endif()
    file(TO_CMAKE_PATH "${d}" d)
    get_filename_component(d "${d}" ABSOLUTE BASE_DIR "${_PSP2I_DEPS_TOP}")
    set(${out} "${d}" PARENT_SCOPE)
endfunction()

# psp2i_dep_entry(<kit file> <sha-var> <url-var> <group-var>): its manifest line.
function(psp2i_dep_entry name sha_out url_out group_out)
    foreach(e IN LISTS PSP2I_DEPS_MANIFEST)
        string(REPLACE "|" ";" f "${e}")
        list(GET f 1 n)
        if(n STREQUAL name)
            list(GET f 0 g)
            list(GET f 2 h)
            list(GET f 3 u)
            set(${sha_out} "${h}" PARENT_SCOPE)
            set(${url_out} "${u}" PARENT_SCOPE)
            set(${group_out} "${g}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    message(FATAL_ERROR "port/cmake/Deps.cmake lists no ${name}")
endfunction()

# psp2i_dep(<kit file> <out-var> [NO_DOWNLOAD] [SEED <file>...])
# <out-var> = the file's path in the kit, its SHA-256 checked; empty when it can't be had.
# SEED: a copy kept by an older build (its build tree); taken into the kit if it is right.
# NO_DOWNLOAD: kit (or seed) only.
function(psp2i_dep name out)
    cmake_parse_arguments(A "NO_DOWNLOAD" "" "SEED" ${ARGN})
    set(${out} "" PARENT_SCOPE)
    psp2i_dep_entry("${name}" sha url group)
    psp2i_deps_dir(kit)
    set(path "${kit}/${name}")
    if(EXISTS "${path}")
        file(SHA256 "${path}" h)
        if(h STREQUAL sha)
            set(${out} "${path}" PARENT_SCOPE)
            return()
        endif()
        message(WARNING "Offline kit: ${path} is not the pinned file (SHA-256 ${h}, wanted ${sha}); not used")
    endif()
    foreach(s IN LISTS A_SEED)
        if(EXISTS "${s}" AND NOT IS_DIRECTORY "${s}")
            file(SHA256 "${s}" h)
            if(h STREQUAL sha)
                get_filename_component(pdir "${path}" DIRECTORY)
                file(MAKE_DIRECTORY "${pdir}")
                file(COPY_FILE "${s}" "${path}" RESULT r)
                if(r EQUAL 0)
                    message(STATUS "Offline kit: ${name} <- ${s}")
                    set(${out} "${path}" PARENT_SCOPE)
                else()                                  # a kit we can't write to: use the copy where it is
                    set(${out} "${s}" PARENT_SCOPE)
                endif()
                return()
            endif()
        endif()
    endforeach()
    get_property(net_failed GLOBAL PROPERTY PSP2I_DEPS_NET_FAILED)
    # Linux builds never download: the kit (or PSP2I_DEPS) has every file,
    # or the build goes on without it and says what to put where. Filling the kit is cmake -P
    # port/cmake/Deps.cmake's job, or PSP2I_ALLOW_DOWNLOAD=ON for one build.
    set(linux_offline OFF)
    if(NOT CMAKE_HOST_WIN32 AND NOT CMAKE_SCRIPT_MODE_FILE AND NOT PSP2I_ALLOW_DOWNLOAD AND NOT "$ENV{PSP2I_ALLOW_DOWNLOAD}" MATCHES "^(1|[Oo][Nn]|[Yy][Ee][Ss]|[Tt][Rr][Uu][Ee])$")
        set(linux_offline ON)
    endif()
    if(A_NO_DOWNLOAD OR linux_offline OR PSP2I_OFFLINE OR "$ENV{PSP2I_OFFLINE}" MATCHES "^(1|[Oo][Nn]|[Yy][Ee][Ss]|[Tt][Rr][Uu][Ee])$" OR net_failed)
        if(NOT A_NO_DOWNLOAD)
            message(WARNING "Offline kit: no ${name}. Put it in ${kit}/ (SHA-256 ${sha}; from ${url}), or make the kit with internet: cmake -P port/cmake/Deps.cmake (docs/BUILDING.md, \"Building without internet\")")
        endif()
        return()
    endif()
    psp2i_dep_download("${name}" "${sha}" "${url}" "${path}" ok)
    if(ok)
        set(${out} "${path}" PARENT_SCOPE)
    else()
        message(WARNING "Offline kit: could not download ${name}. Put it in ${kit}/ (SHA-256 ${sha}; from ${url}), or make the kit with internet: cmake -P port/cmake/Deps.cmake (docs/BUILDING.md, \"Building without internet\")")
    endif()
endfunction()

# psp2i_dep_download(<kit file> <sha> <url> <path> <ok-var>): <url> -> <path>.part, checked,
# renamed to <path>. A failed connection marks the network as down for the rest of this run.
function(psp2i_dep_download name sha url path ok_out)
    set(${ok_out} FALSE PARENT_SCOPE)
    get_filename_component(pdir "${path}" DIRECTORY)
    file(MAKE_DIRECTORY "${pdir}")
    message(STATUS "Offline kit: downloading ${name}")
    file(DOWNLOAD "${url}" "${path}.part" STATUS st TIMEOUT 300 INACTIVITY_TIMEOUT 30)
    list(GET st 0 code)
    if(NOT code EQUAL 0)
        file(REMOVE "${path}.part")
        list(GET st 1 why)
        message(STATUS "Offline kit: ${name}: download failed (${code}: ${why})")
        if(code EQUAL 5 OR code EQUAL 6 OR code EQUAL 7 OR code EQUAL 28 OR code EQUAL 35)   # no proxy, no DNS, no connection, timeout, TLS
            set_property(GLOBAL PROPERTY PSP2I_DEPS_NET_FAILED TRUE)
        endif()
        return()
    endif()
    file(SHA256 "${path}.part" h)
    if(NOT h STREQUAL sha)
        file(REMOVE "${path}.part")
        message(WARNING "Offline kit: the download of ${name} has SHA-256 ${h}, not the pinned ${sha}; not used")
        return()
    endif()
    file(RENAME "${path}.part" "${path}")
    set(${ok_out} TRUE PARENT_SCOPE)
endfunction()

# ---- script mode: make or check the kit ------------------------------------------------
if(CMAKE_SCRIPT_MODE_FILE AND CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    if(POLICY CMP0057)   # IN_LIST (on by default from CMake 3.3 projects; a -P script has no project: CMake 3.x needs it set)
        cmake_policy(SET CMP0057 NEW)
    endif()
    psp2i_deps_dir(kit)
    if(NAME)                                            # one file
        psp2i_dep("${NAME}" got)
        if(NOT got)
            message(FATAL_ERROR "Offline kit: no ${NAME}")
        endif()
        return()
    endif()
    if(ALL)
        set(groups win linux any)
    elseif(CMAKE_HOST_WIN32)
        set(groups win any)
    else()
        set(groups linux any)
    endif()
    message(STATUS "Offline kit: ${kit} (for: ${groups})")
    set(missing 0)
    set(lines "")
    foreach(e IN LISTS PSP2I_DEPS_MANIFEST)
        string(REPLACE "|" ";" f "${e}")
        list(GET f 0 g)
        list(GET f 1 n)
        list(GET f 2 sha)
        list(GET f 3 url)
        string(APPEND lines "${n}\n    SHA-256 ${sha}\n    ${url}\n")
        if(NOT g IN_LIST groups)
            continue()
        endif()
        set(path "${kit}/${n}")
        set(state "missing")
        if(EXISTS "${path}")
            file(SHA256 "${path}" h)
            if(h STREQUAL sha)
                set(state "ok")
            else()
                set(state "WRONG (SHA-256 ${h})")
            endif()
        endif()
        if(NOT state STREQUAL "ok" AND NOT CHECK)
            get_property(net_failed GLOBAL PROPERTY PSP2I_DEPS_NET_FAILED)
            if(NOT net_failed)
                psp2i_dep_download("${n}" "${sha}" "${url}" "${path}" ok)
                if(ok)
                    set(state "downloaded")
                endif()
            endif()
        endif()
        message(STATUS "  ${state}: ${n}")
        if(NOT state STREQUAL "ok" AND NOT state STREQUAL "downloaded")
            math(EXPR missing "${missing} + 1")
        endif()
    endforeach()
    if(NOT CHECK)
        file(MAKE_DIRECTORY "${kit}")
        file(WRITE "${kit}/README.txt"
"PSP2i Recompiled: the offline kit (written by: cmake -P port/cmake/Deps.cmake)

The builds take these files from this folder before they try the internet, and use each
one only when its SHA-256 is the one below (port/cmake/Deps.cmake pins them). Keep this
folder, or copy it next to the scripts (deps) on a PC without internet, or point the
environment variable PSP2I_DEPS at it. A missing file can be downloaded by hand from the
address below and put here under the same name (subfolders included).

The C++ build tools are not in it; docs/BUILDING.md, \"Building without internet\", says
how to keep an offline copy of Visual Studio's.

${lines}")
    endif()
    if(missing GREATER 0)
        message(FATAL_ERROR "Offline kit: ${missing} file(s) missing or wrong (see above)")
    endif()
    message(STATUS "Offline kit: complete")
endif()
