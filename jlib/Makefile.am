if HAVE_METAL
metal_subdirs = metal
else
metal_subdirs =
endif

SUBDIRS = sys util crypt media net math x gl glu glx glfw ai $(metal_subdirs) apps
EXTRA_DIST = jlib.pc.in

pkgconfigdir		= $(libdir)/pkgconfig
pkgconfig_DATA		= jlib-$(JLIB_RELEASE).pc
