default: all

top_builddir = ../..
include $(top_builddir)/src/Makefile.global

PKG_CONFIG ?= pkg-config
ARROW_CPPFLAGS := $(filter-out -std=%,$(shell $(PKG_CONFIG) --cflags arrow 2>/dev/null))
PG_CPPFLAGS = -I$(top_srcdir)/gpcontrib/arrow_kit -I$(top_srcdir)/gpcontrib/arrow_kit/common $(ARROW_CPPFLAGS)
DL_CXX_STD ?= -std=c++17
PG_CXXFLAGS = $(DL_CXX_STD)

LIBARROW_KIT = libarrow_kit.a
EXTRA_CLEAN = $(LIBARROW_KIT) $(OBJS)
OBJS = common/dl_err.o format/arrow_decode.o format/arrow_memory_pool.o format/vec_kernel.o

all: $(LIBARROW_KIT)

$(OBJS): | directories

directories:
	$(MKDIR_P) common format

$(LIBARROW_KIT): $(OBJS)
	$(AR) $(AROPT) $@ $^

include $(top_srcdir)/contrib/contrib-global.mk

.PHONY: all directories
