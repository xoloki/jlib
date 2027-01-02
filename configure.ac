# Process this file with autoconf to produce a configure script.-*- autoconf -*-
AC_PREREQ([2.69])
AC_INIT([jlib], [2.0.0], [xoloki@gmail.com])

AC_CONFIG_SRCDIR([jlib/sys/sys.hh])
AC_CONFIG_MACRO_DIRS([m4])

dnl Say which package is missing, rather than letting m4 guess badly.
dnl
dnl These two macro sets are not part of autoconf, and each fails in its own
dnl unhelpful way when absent:
dnl
dnl   pkg.m4 (pkg-config).  PKG_CHECK_MODULES goes unexpanded, so its
dnl   *arguments* reach configure verbatim -- and autoconf then complains
dnl   about whatever AC_ token is nested inside one, 180 lines further down
dnl   than the real problem.  Observed as
dnl   "configure.ac:188: error: possibly undefined macro: AC_CHECK_LIB",
dnl   which names a core macro that is obviously defined.
dnl
dnl   autoconf-archive (AX_*).  Worse: autoconf's m4_pattern_forbid covers
dnl   AC_, AH_, AU_ and AM_ but not AX_, so a missing AX_PTHREAD is not
dnl   reported at all.  autoreconf succeeds, writes a configure with the
dnl   macro name still in it, and the failure surfaces much later as
dnl   "AX_PTHREAD: command not found".
m4_ifndef([PKG_PROG_PKG_CONFIG],
  [m4_fatal([pkg.m4 not found.  Install pkg-config (Debian/Ubuntu: pkg-config, Fedora: pkgconf-pkg-config) and re-run autoreconf.])])
m4_ifndef([AX_PTHREAD],
  [m4_fatal([autoconf-archive not found.  Install it (Debian/Ubuntu: autoconf-archive, Fedora: autoconf-archive) and re-run autoreconf.])])
AC_CONFIG_HEADERS([config.h])

AM_INIT_AUTOMAKE([foreign subdir-objects])
AM_SILENT_RULES([yes])

AC_CANONICAL_HOST

JLIB_MAJOR_VERSION=2
JLIB_MINOR_VERSION=0
JLIB_MICRO_VERSION=0

AC_DEFINE_UNQUOTED([JLIB_MAJOR_VERSION], [$JLIB_MAJOR_VERSION], [jlib major version])
AC_DEFINE_UNQUOTED([JLIB_MINOR_VERSION], [$JLIB_MINOR_VERSION], [jlib minor version])
AC_DEFINE_UNQUOTED([JLIB_MICRO_VERSION], [$JLIB_MICRO_VERSION], [jlib micro version])

# +1 : ? : +1  == new interface that does not break old one
# +1 : ? : 0   == new interface that breaks old one
#  ? : ? : 0   == no new interfaces, but breaks apps
#  ? :+1 : ?   == just some internal changes, nothing breaks but might work
#                 better
# CURRENT : REVISION : AGE
# 2.0 breaks the 1.2 interface: C++20 is required where it was not, libsigc++
# is gone from the public headers, and the licence changed.  So CURRENT goes
# up and both REVISION and AGE go to zero -- this library is compatible with
# nothing that came before it.
#
# It had read 6:6:1 since the 2011 CVS import, through all of that, which
# meant the soname claimed a compatibility that had not been true for years.
libj_so_version="7:0:0"

jlib_version="$JLIB_MAJOR_VERSION.$JLIB_MINOR_VERSION.$JLIB_MICRO_VERSION"
jlib_release="$JLIB_MAJOR_VERSION.$JLIB_MINOR_VERSION"

AC_SUBST([JLIB_VERSION], [$jlib_version])
AC_SUBST([JLIB_RELEASE], [$jlib_release])
AC_SUBST([LIBJ_SO_VERSION], [$libj_so_version])

dnl ------------------------------------------------------------------
dnl Toolchain
dnl ------------------------------------------------------------------

AC_PROG_CXX

dnl Objective-C++, for jlib/metal.  Metal's API is Objective-C, so its .mm
dnl files need this even though nothing else in the tree does -- and automake
dnl refuses to emit rules for a .mm without it.  Harmless where there is no
dnl Objective-C++ compiler: the module that uses it is gated on HAVE_METAL.
AC_PROG_OBJCXX
AM_PROG_AR
LT_INIT
AC_LANG([C++])

dnl Select strict C++20.  This is done directly rather than through
dnl AX_CXX_COMPILE_STDCXX because that macro's ext/noext argument handling
dnl differs between autoconf-archive releases (serial 23 drives the MSVC
dnl -std:c++NN spelling from its "ext" branch), and because an explicit probe
dnl keeps bootstrapping independent of autoconf-archive being installed.
dnl Strict c++20 is deliberate: it rejects GNU extensions, which is what we
dnl want from a portability cleanup targeting both clang and gcc.
AC_MSG_CHECKING([whether $CXX accepts -std=c++20])
jlib_save_CXX="$CXX"
CXX="$CXX -std=c++20"
AC_COMPILE_IFELSE(
  [AC_LANG_PROGRAM([[#include <version>
                     #include <string>]],
                   [[static_assert(__cplusplus >= 202002L);
                     std::string s = "c++20";]])],
  [AC_MSG_RESULT([yes])
   jlib_cxx_std="-std=c++20"],
  [CXX="$jlib_save_CXX"
   AC_MSG_RESULT([no])
   AC_MSG_ERROR([a C++20 compiler is required (clang 15+ or gcc 11+)])])

dnl Falling off the end of a value-returning function is undefined behaviour,
dnl not merely a diagnostic: at -O2 the compiler treats the path as
dnl unreachable and emits no epilogue.  do_hash() in jlib/crypt/curve.hh did
dnl exactly this and crashed inside _Unwind_Resume with no exception in
dnl flight.  A missing return is never intentional, so make it fatal.
AX_CHECK_COMPILE_FLAG([-Werror=return-type],
                      [CXXFLAGS="$CXXFLAGS -Werror=return-type"], [], [-Werror])

dnl Clang warns on '/*' inside a block comment, by default rather than under
dnl -Wall, and jlib's route patterns end in exactly that sequence: files("/*"),
dnl protect("/admin/*") and site(...).files("/static/*") are the API's own
dnl syntax, so a doc comment that shows a wildcard pattern cannot avoid it.
dnl 238 instances over 20 sites, every one deliberate text rather than a nested
dnl comment, 14 of them in net/http_server.hh where the patterns are specified.
dnl The warning's other half -- a backslash-continued // comment, which really
dnl does swallow the line after it -- matches nothing in the tree, so there is
dnl nothing being guarded here to lose.  Measured rather than assumed: g++ 13.3
dnl reports none of the 238 with or without this flag, because for gcc the
dnl warning is under -Wall and nothing here passes -Wall -- so on Linux the flag
dnl is a no-op and this is a clang-only annoyance.
AX_CHECK_COMPILE_FLAG([-Wno-comment],
                      [CXXFLAGS="$CXXFLAGS -Wno-comment"], [], [-Werror])

dnl The same three flags for Objective-C++, which automake drives with its own
dnl variable: a .mm file takes OBJCXXFLAGS and sees nothing of CXX or CXXFLAGS.
dnl Missed until #393 -- the standard went on CXX alone, so every .mm in
dnl jlib/metal and tools/perf compiled in the driver's default mode, which is
dnl below C++17.  It worked only because clang takes the features as extensions
dnl and says so; six -Wc++17-extensions warnings under --enable-perf were the
dnl symptom, and the cost was that the Metal backend had neither C++20 nor the
dnl -Werror=return-type above, whose whole point is a crash at -O2.
dnl
dnl Probed in the Objective-C++ language rather than inherited from the C++
dnl probe, because OBJCXX is a separate variable and may be a stub where there
dnl is no Objective-C++ compiler -- in which case these do not apply and nothing
dnl compiles a .mm anyway, jlib/metal being gated on HAVE_METAL.
AC_LANG_PUSH([Objective C++])
AX_CHECK_COMPILE_FLAG([-std=c++20],
                      [OBJCXXFLAGS="$OBJCXXFLAGS -std=c++20"], [], [-Werror])
AX_CHECK_COMPILE_FLAG([-Werror=return-type],
                      [OBJCXXFLAGS="$OBJCXXFLAGS -Werror=return-type"], [], [-Werror])
AX_CHECK_COMPILE_FLAG([-Wno-comment],
                      [OBJCXXFLAGS="$OBJCXXFLAGS -Wno-comment"], [], [-Werror])
AC_LANG_POP([Objective C++])

dnl ------------------------------------------------------------------
dnl Hardening
dnl ------------------------------------------------------------------
dnl
dnl What a distribution asks of its packages, for who builds this by hand as
dnl well: a mistake in here ends the program, where it can, and does not go on
dnl with whatever was in memory.  Most of jlib reads what strangers send.
dnl
dnl What is there already, by the compiler's own default or by the flags that
dnl somebody gives, is left as it is.  A build with a sanitizer gets the bounds
dnl checks and no more.  Those it has not got: s[3] of a string_view of three, in
dnl a string of six, is all the same to it.  And what ends a program here is what
dnl a stranger could end a server with, so it is for the fuzzers to find.  The
dnl rest it sees better, and the two are in each other's way.
AC_ARG_ENABLE([hardening],
  [AS_HELP_STRING([--disable-hardening],
     [build without bounds checks, stack protection and the like])],
  [], [enable_hardening=yes])

jlib_harden_has=
PIE_CXXFLAGS=
PIE_LDFLAGS=

AS_IF([test "x$enable_hardening" = xyes], [
  dnl The library's own: v[i] of a vector that is shorter, front() of an empty
  dnl string.  Measured: nothing with libc++, whose cheapest kind this is, and up
  dnl to three tenths with libstdc++ in what the abnf parser does.  In CPPFLAGS,
  dnl so that the Objective-C++ has it too.
  AC_MSG_CHECKING([for the bounds checks of the C++ library])
  AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <version>
#if !defined(_LIBCPP_VERSION) || defined(__GLIBCXX__)
#error no
#endif]], [])],
    [jlib_checks=_LIBCPP_HARDENING_MODE
     jlib_checks_are=_LIBCPP_HARDENING_MODE_FAST],
    [AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <version>
#ifndef __GLIBCXX__
#error no
#endif]], [])],
      [jlib_checks=_GLIBCXX_ASSERTIONS
       jlib_checks_are=1],
      [jlib_checks=])])
  AS_IF([test "x$jlib_checks" != x],
    [AS_CASE([" $CPPFLAGS $CXXFLAGS "], [*"$jlib_checks"*], [],
       [CPPFLAGS="$CPPFLAGS -D$jlib_checks=$jlib_checks_are"])
     jlib_harden_has="$jlib_harden_has bounds"])
  AC_MSG_RESULT([${jlib_checks:-none}])
])

AS_CASE([" $CXXFLAGS "], [*-fsanitize=*],
  [AS_IF([test "x$enable_hardening" = xyes], [enable_hardening=sanitizer])])

AS_IF([test "x$enable_hardening" = xyes], [
  dnl The C library's, of which there are more kinds with glibc than macOS has on
  dnl by itself.  They need an optimizer, and without one glibc says so.
  AS_CASE([$host_os], [darwin*], [], [
    AC_MSG_CHECKING([whether to ask for _FORTIFY_SOURCE])
    jlib_save_CPPFLAGS="$CPPFLAGS"
    jlib_save_CXXFLAGS="$CXXFLAGS"
    CXXFLAGS="$CXXFLAGS -Werror"
    AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <cstring>
#ifndef _FORTIFY_SOURCE
#error no
#endif]], [])],
      [AC_MSG_RESULT([it is on])
       jlib_harden_has="$jlib_harden_has fortify"],
      [CPPFLAGS="$CPPFLAGS -D_FORTIFY_SOURCE=3"
       AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <cstring>]], [])],
         [AC_MSG_RESULT([yes])
          jlib_save_CPPFLAGS="$CPPFLAGS"
          jlib_harden_has="$jlib_harden_has fortify"],
         [AC_MSG_RESULT([no])])])
    CPPFLAGS="$jlib_save_CPPFLAGS"
    CXXFLAGS="$jlib_save_CXXFLAGS"])

  dnl A return address that was written over, a stack that grew into something
  dnl else, and a jump to where no function begins.  Each only where the compiler
  dnl has it without a word.
  m4_foreach_w([jlib_flag], [-fstack-protector-strong -fstack-clash-protection], [
    AX_CHECK_COMPILE_FLAG(jlib_flag,
      [CXXFLAGS="$CXXFLAGS jlib_flag"
       OBJCXXFLAGS="$OBJCXXFLAGS jlib_flag"
       AS_CASE([jlib_flag], [*protector*], [jlib_harden_has="$jlib_harden_has stack"])], [], [-Werror])])

  AS_CASE([$host],
    [x86_64-*-linux*],
      [AX_CHECK_COMPILE_FLAG([-fcf-protection],
         [CXXFLAGS="$CXXFLAGS -fcf-protection"], [], [-Werror])],
    [aarch64-*-linux*],
      [AX_CHECK_COMPILE_FLAG([-mbranch-protection=standard],
         [CXXFLAGS="$CXXFLAGS -mbranch-protection=standard"], [], [-Werror])])

  dnl The tables that the linker made are read-only before the program begins.
  dnl macOS has no such flags, and does it by itself.
  AC_MSG_CHECKING([whether the linker takes -z relro and -z now])
  jlib_save_LDFLAGS="$LDFLAGS"
  LDFLAGS="$LDFLAGS -Wl,-z,relro -Wl,-z,now"
  AC_LINK_IFELSE([AC_LANG_PROGRAM([], [])],
    [AC_MSG_RESULT([yes])
     jlib_harden_has="$jlib_harden_has relro"],
    [AC_MSG_RESULT([no])
     LDFLAGS="$jlib_save_LDFLAGS"])

  dnl A program at another address each time.  For jlib/apps only: libtool has its
  dnl own way with a library, and -pie in LDFLAGS would be in the way of that.
  AC_MSG_CHECKING([whether programs are made to be put anywhere])
  AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#if !defined(__PIE__) && !defined(__APPLE__)
#error no
#endif]], [])],
    [AC_MSG_RESULT([yes])
     jlib_harden_has="$jlib_harden_has pie"],
    [AS_IF([test "x$enable_shared" != xno],
       [PIE_CXXFLAGS=-fPIE
        PIE_LDFLAGS=-pie
        jlib_harden_has="$jlib_harden_has pie"])
     AC_MSG_RESULT([${PIE_LDFLAGS:-no}])])

  AC_DEFINE([JLIB_HARDENED], [1], [built with what configure calls hardening])
])

AC_SUBST([PIE_CXXFLAGS])
AC_SUBST([PIE_LDFLAGS])

AX_PTHREAD([], [AC_MSG_ERROR([a working pthread implementation is required])])
LIBS="$PTHREAD_LIBS $LIBS"
CXXFLAGS="$CXXFLAGS $PTHREAD_CFLAGS"

dnl ------------------------------------------------------------------
dnl Host platform
dnl ------------------------------------------------------------------

case $host_os in
  darwin*) jlib_darwin=yes ;;
  *)       jlib_darwin=no  ;;
esac
AM_CONDITIONAL([DARWIN], [test "x$jlib_darwin" = xyes])

dnl ------------------------------------------------------------------
dnl System headers
dnl
dnl The C++ standard library headers this used to probe for are all
dnl mandated by C++20 and no longer worth checking.  Only the POSIX and
dnl platform headers that actually gate behaviour remain.
dnl ------------------------------------------------------------------

AC_CHECK_HEADERS([arpa/inet.h netinet/in.h netdb.h sys/socket.h sys/ioctl.h \
                  sys/types.h sys/time.h sys/stat.h unistd.h fcntl.h \
                  dirent.h paths.h pthread.h regex.h], [],
                 [AC_MSG_ERROR([required POSIX header $ac_header not found])])

AC_MSG_CHECKING([whether <paths.h> defines _PATH_MAILDIR])
AC_COMPILE_IFELSE(
  [AC_LANG_PROGRAM([[#include <paths.h>]],
                   [[const char* SYS_MAIL_DIR = _PATH_MAILDIR;]])],
  [AC_MSG_RESULT([yes])],
  [AC_MSG_RESULT([no])
   AC_DEFINE_UNQUOTED([_PATH_MAILDIR], ["/var/spool/mail"],
                      [fill in missing system maildir path])])

dnl ------------------------------------------------------------------
dnl Required dependencies
dnl ------------------------------------------------------------------

PKG_PROG_PKG_CONFIG

PKG_CHECK_MODULES([JSONC],   [json-c >= 0.9])
PKG_CHECK_MODULES([OPENSSL], [openssl >= 1.1])

dnl ------------------------------------------------------------------
dnl Optional dependencies
dnl ------------------------------------------------------------------

dnl libsodium, and specifically a build with the ristretto255 primitives,
dnl gates the elliptic curve code in jlib/crypt.
have_sodium=no
have_ristretto=no
PKG_CHECK_MODULES([SODIUM], [libsodium >= 1.0.18], [have_sodium=yes], [have_sodium=no])
AS_IF([test "x$have_sodium" = xyes],
  [jlib_save_CPPFLAGS="$CPPFLAGS"
   CPPFLAGS="$CPPFLAGS $SODIUM_CFLAGS"
   AC_CHECK_HEADER([sodium/crypto_core_ristretto255.h],
                   [have_ristretto=yes], [have_ristretto=no])
   CPPFLAGS="$jlib_save_CPPFLAGS"])
AS_IF([test "x$have_sodium" = xyes && test "x$have_ristretto" = xno],
      [AC_MSG_WARN([libsodium lacks ristretto255: not building elliptic curve code])])
AM_CONDITIONAL([HAVE_SODIUM],
               [test "x$have_sodium" = xyes && test "x$have_ristretto" = xyes])

dnl Password hashing is libsodium too, and deliberately NOT gated on
dnl HAVE_SODIUM -- which is really "sodium with ristretto255", because that is
dnl what the elliptic curve code needs.  crypto_pwhash needs neither ristretto
dnl nor anything past 1.0.18, so gating it on HAVE_SODIUM would lose
dnl jhttpd's authentication on a libsodium that is perfectly capable of it.
dnl
dnl Substituted rather than AC_DEFINEd for the reason the reactor flags are:
dnl no source in jlib/apps includes config.h.
AM_CONDITIONAL([HAVE_PWHASH], [test "x$have_sodium" = xyes])

PWHASH_CPPFLAGS=
AS_IF([test "x$have_sodium" = xyes], [PWHASH_CPPFLAGS="-DHAVE_PWHASH"])
AC_SUBST([PWHASH_CPPFLAGS])

dnl OpenPGP, in libjgpg, and jgpg which uses it.
PKG_CHECK_MODULES([GPGME], [gpgme >= 1.7], [have_gpgme=yes], [have_gpgme=no])
AM_CONDITIONAL([HAVE_GPGME], [test "x$have_gpgme" = xyes])

PKG_CHECK_MODULES([PORTAUDIO], [portaudio-2.0 >= 19],
                  [have_portaudio=yes], [have_portaudio=no])
AM_CONDITIONAL([HAVE_PORTAUDIO], [test "x$have_portaudio" = xyes])

dnl GLFW replaces GLUT as the portable windowing backend.
PKG_CHECK_MODULES([GLFW], [glfw3 >= 3.3], [have_glfw=yes], [have_glfw=no])
AM_CONDITIONAL([HAVE_GLFW], [test "x$have_glfw" = xyes])

dnl iconv, for a page that is not in UTF-8.  In the C library on Linux and in
dnl one of its own on macOS.  Tried with the header, because GNU's renames the
dnl function and Apple's does not, and a name alone would find the wrong one.
AC_MSG_CHECKING([for iconv])
ICONV_LIBS=
have_iconv=no
jlib_save_LIBS=$LIBS
for jlib_iconv in "" -liconv; do
  LIBS="$jlib_iconv $jlib_save_LIBS"
  AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <iconv.h>]],
                                  [[iconv_close(iconv_open("UTF-8", "CP1252"));]])],
                 [have_iconv=yes; ICONV_LIBS=$jlib_iconv; break])
done
LIBS=$jlib_save_LIBS
AC_MSG_RESULT([$have_iconv $ICONV_LIBS])
AS_IF([test "x$have_iconv" = xno], [AC_MSG_ERROR([iconv was not found])])
AC_SUBST([ICONV_LIBS])

dnl ncurses, for the jtui front end.  Two names because Apple ships a .pc for
dnl "ncurses" while several Linuxes only have "ncursesw", and a plain -lncurses
dnl as a last resort for the ones with the library and no pkg-config file at
dnl all -- which is where macOS was before its Command Line Tools grew one.
PKG_CHECK_MODULES([CURSES], [ncursesw], [have_curses=yes],
  [PKG_CHECK_MODULES([CURSES], [ncurses], [have_curses=yes],
    [AC_CHECK_LIB([ncurses], [initscr],
      [have_curses=yes; CURSES_LIBS=-lncurses; CURSES_CFLAGS=],
      [have_curses=no])])])
AM_CONDITIONAL([HAVE_CURSES], [test "x$have_curses" = xyes])

dnl ------------------------------------------------------------------
dnl Windowing and graphics
dnl
dnl X11 and GLX are Linux-only here; macOS gets OpenGL through a
dnl framework and has no GLX at all.
dnl ------------------------------------------------------------------

have_x=no
have_gl=no
have_glu=no
have_glx=no

AS_IF([test "x$jlib_darwin" = xyes],
  [dnl Apple ships GL and GLU inside OpenGL.framework.  Both are deprecated
   dnl but present and functional; jlib.s rendering is fixed-function
   dnl 1.1/1.2, which needs the legacy 2.1 context they give.
   have_gl=yes
   have_glu=yes
   GL_CFLAGS=""
   GL_LIBS="-framework OpenGL"
   GLU_CFLAGS=""
   GLU_LIBS="-framework OpenGL"
   AC_SUBST([GL_CFLAGS])
   AC_SUBST([GL_LIBS])
   AC_SUBST([GLU_CFLAGS])
   AC_SUBST([GLU_LIBS])
],
  [PKG_CHECK_MODULES([X11],  [x11 xext], [have_x=yes],   [have_x=no])
   PKG_CHECK_MODULES([GL],   [gl],       [have_gl=yes],  [have_gl=no])
   PKG_CHECK_MODULES([GLU],  [glu],      [have_glu=yes], [have_glu=no])
   dnl GLX lives inside libGL and needs an X connection.
   AS_IF([test "x$have_gl" = xyes && test "x$have_x" = xyes],
         [have_glx=yes], [have_glx=no])])

AM_CONDITIONAL([HAVE_X],    [test "x$have_x"    = xyes])
AM_CONDITIONAL([HAVE_GL],   [test "x$have_gl"   = xyes])
AM_CONDITIONAL([HAVE_GLU],  [test "x$have_glu"  = xyes])
AM_CONDITIONAL([HAVE_GLX],  [test "x$have_glx"  = xyes])

dnl ------------------------------------------------------------------
dnl Linux joystick API, used by jlib/sys/joystick.hh
dnl ------------------------------------------------------------------

AC_CHECK_HEADERS([linux/joystick.h], [have_joystick=yes], [have_joystick=no])
AM_CONDITIONAL([HAVE_JOYSTICK], [test "x$have_joystick" = xyes])

dnl ------------------------------------------------------------------
dnl Metal (Apple GPU compute), for jlib/metal
dnl ------------------------------------------------------------------

dnl Frameworks rather than headers: Metal and MetalPerformanceShaders ship
dnl with the OS and have no pkg-config.  The compile test also settles whether
dnl the toolchain can build Objective-C++ at all, which is what jlib/metal is
dnl written in -- the headers there are plain C++ so nothing else has to be.
dnl
dnl Note this buys float and half only.  Metal Shading Language has no double
dnl ("'double' is not supported in Metal", straight from the compiler), which
dnl is why jlib/metal offers gemm<float> and nothing wider.

AC_ARG_WITH([metal],
  [AS_HELP_STRING([--without-metal],
                  [do not build the Metal GPU backend even on macOS])],
  [want_metal=$withval], [want_metal=yes])

have_metal=no
AS_IF([test "x$want_metal" != xno],
  [AC_MSG_CHECKING([for Metal and MetalPerformanceShaders])
   jlib_save_LIBS="$LIBS"
   LIBS="$LIBS -framework Metal -framework MetalPerformanceShaders -framework Foundation"
   AC_LINK_IFELSE(
     [AC_LANG_PROGRAM([[]], [[]])],
     [have_metal=yes], [have_metal=no])
   LIBS="$jlib_save_LIBS"
   AC_MSG_RESULT([$have_metal])])

AS_IF([test "x$have_metal" = xyes],
  [METAL_LIBS="-framework Metal -framework MetalPerformanceShaders -framework Foundation"],
  [METAL_LIBS=""])
AC_SUBST([METAL_LIBS])
AM_CONDITIONAL([HAVE_METAL], [test "x$have_metal" = xyes])

dnl ------------------------------------------------------------------
dnl tools/perf -- the measurement programs
dnl ------------------------------------------------------------------
dnl
dnl Off by default and never part of `make check`.  They need a model file,
dnl they take minutes, and what they emit is a number to read rather than a
dnl pass or a fail.  In the tree because every performance number in #158 and
dnl after came from them while they lived outside it, unreviewed, and one was
dnl wrong by a factor of fifteen -- see #197.

AC_ARG_ENABLE([perf],
  [AS_HELP_STRING([--enable-perf],
                  [build the performance measurement tools in tools/perf])],
  [want_perf=$enableval], [want_perf=no])

dnl ------------------------------------------------------------------
dnl I/O multiplexer.  poll(2) is built everywhere; the native one is extra,
dnl and JLIB_SYS_REACTOR picks between them at run time so that one `make
dnl check` covers both on one machine.  A fallback that compiles and is never
dnl run is a fallback that does not work.
dnl ------------------------------------------------------------------

AC_CHECK_HEADERS([sys/event.h], [have_kqueue=yes], [have_kqueue=no],
                 [#include <sys/types.h>])
AC_CHECK_HEADERS([sys/epoll.h], [have_epoll=yes], [have_epoll=no])

AS_IF([test "x$have_kqueue" = xyes], [have_epoll=no])

AM_CONDITIONAL([HAVE_KQUEUE], [test "x$have_kqueue" = xyes])
AM_CONDITIONAL([HAVE_EPOLL],  [test "x$have_epoll"  = xyes])

dnl The compiler needs to know too, and AC_CHECK_HEADERS only defines
dnl HAVE_SYS_EVENT_H.  Substituted rather than AC_DEFINEd because no source in
dnl jlib/sys includes config.h, and HAVE_METAL already works this way.
REACTOR_CPPFLAGS=
AS_IF([test "x$have_kqueue" = xyes],
      [REACTOR_CPPFLAGS="-DHAVE_KQUEUE"])
AS_IF([test "x$have_epoll" = xyes],
      [REACTOR_CPPFLAGS="-DHAVE_EPOLL"])
AC_SUBST([REACTOR_CPPFLAGS])

AM_CONDITIONAL([HAVE_PERF], [test "x$want_perf" = xyes])

dnl ------------------------------------------------------------------
dnl The system's keeping of secrets, for sys::keychain.  Elsewhere it says that
dnl there is none.
dnl ------------------------------------------------------------------

KEYCHAIN_CPPFLAGS=
KEYCHAIN_LIBS=
have_keychain=no
AC_CHECK_HEADER([Security/SecItem.h],
  [AS_CASE([$host_os],
     [darwin*],
     [have_keychain=yes
      KEYCHAIN_CPPFLAGS="-DHAVE_KEYCHAIN"
      KEYCHAIN_LIBS="-framework Security -framework CoreFoundation"])])
AC_SUBST([KEYCHAIN_CPPFLAGS])
AC_SUBST([KEYCHAIN_LIBS])

dnl ------------------------------------------------------------------
dnl Installed pkg-config file
dnl ------------------------------------------------------------------

dnl This must list only libraries that are actually built.
jlib_libs="-ljai -ljnet -ljutil -ljsys"
AS_IF([test "x$have_ristretto" = xyes], [jlib_libs="-ljcrypt $jlib_libs"])
AS_IF([test "x$have_gpgme" = xyes], [jlib_libs="-ljgpg $jlib_libs"])
AS_IF([test "x$have_portaudio" = xyes], [jlib_libs="-ljmedia $jlib_libs"])
AS_IF([test "x$have_x"    = xyes], [jlib_libs="-ljx $jlib_libs"])
AS_IF([test "x$have_glx"  = xyes], [jlib_libs="-ljglx $jlib_libs"])
AS_IF([test "x$have_glfw" = xyes], [jlib_libs="-ljglfw $jlib_libs"])
AS_IF([test "x$have_glu"  = xyes], [jlib_libs="-ljglu $jlib_libs"])
AS_IF([test "x$have_gl"   = xyes], [jlib_libs="-ljgl $jlib_libs"])
AS_IF([test "x$have_metal" = xyes], [jlib_libs="-ljmetal $jlib_libs"])

AC_SUBST([JLIB_PC_CFLAGS], ["-I\${includedir}/jlib-$jlib_release"])
AC_SUBST([JLIB_PC_LIBS],   ["-L\${libdir} $jlib_libs"])

AC_CONFIG_FILES([Makefile
    jlib/Makefile
    jlib/crypt/Makefile
    jlib/gl/Makefile
    jlib/glu/Makefile
    jlib/glx/Makefile
    jlib/glfw/Makefile
    jlib/math/Makefile
    jlib/media/Makefile
    jlib/net/Makefile
    jlib/sys/Makefile
    jlib/util/Makefile
    jlib/x/Makefile
    jlib/ai/Makefile
    jlib/metal/Makefile
    jlib/apps/Makefile
    tests/Makefile
    tools/perf/Makefile
    jlib/jlib-${JLIB_RELEASE}.pc:jlib/jlib.pc.in
])

AC_OUTPUT

AS_CASE([" $CXXFLAGS "], [*-fsanitize=*address*],
  [AC_MSG_WARN([with AddressSanitizer sys::box has no walls, so that jynx, jicama and jmail
  read what strangers sent in the open.  This is a build for finding mistakes, and
  not one to use.])])

AC_MSG_NOTICE([

  jlib $jlib_version

    host ................. $host
    C++ standard ......... C++20 ($CXX)
    hardening ............ $enable_hardening:${jlib_harden_has:- none}

  required
    json-c ............... yes
    openssl .............. yes

  optional
    libsodium/ristretto .. $have_sodium/$have_ristretto
    gpgme ................ $have_gpgme
    portaudio ............ $have_portaudio
    glfw ................. $have_glfw
    ncurses .............. $have_curses
    metal ................ $have_metal

  windowing
    x11 .................. $have_x
    opengl ............... $have_gl
    glu .................. $have_glu
    glx .................. $have_glx

  platform
    linux joystick ....... $have_joystick

  reactor
    poll ................. yes
    kqueue ............... $have_kqueue
    keychain ............. $have_keychain
    epoll ................ $have_epoll

  tools
    tools/perf ........... $want_perf

  legacy
])
