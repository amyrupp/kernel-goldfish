srctree=../../../..

# NOTE: assumes that qemu2 has been built.  References the following derived files:
# ${EMU_ROOT}/qemu/objs/build/qemu2-qapi-auto-generated/qapi-types.h
# ${EMU_ROOT}/external/qemu/objs/build/intermediates64/qemu-system-i386/hw/misc/android_pipe.o
# ${EMU_ROOT}/external/qemu/objs/build/intermediates64/android-emu/android/emulation/AndroidPipe.o

KBUILD_SRC=1

KBUILD_CPPFLAGS := -D__KERNEL__

KBUILD_CFLAGS   := -Wall -Wundef -Wstrict-prototypes -Wno-trigraphs \
		   -fno-strict-aliasing -fno-common \
		   -Werror-implicit-function-declaration \
		   -Wno-format-security \
		   -fno-delete-null-pointer-checks

KBUILD_CPLUSPLUS_FLAGS   := -std=c++11

hdr-arch=x86
# Use USERINCLUDE when you must reference the UAPI directories only.
USERINCLUDE    := \
		-I$(srctree)/arch/$(hdr-arch)/include/uapi \
		-Iarch/$(hdr-arch)/include/generated/uapi \
		-I$(srctree)/include/uapi \
		-Iinclude/generated/uapi \
                -include $(srctree)/include/linux/kconfig.h

# Use LINUXINCLUDE when you must reference the include/ directory.
# Needed to be compatible with the O= option
LINUXINCLUDE    := \
		-I$(srctree)/arch/$(hdr-arch)/include \
		-Iarch/$(hdr-arch)/include/generated \
		$(if $(KBUILD_SRC), -I$(srctree)/include) \
		-Iinclude \
		$(USERINCLUDE)

EMUINCLUDE	:= \
		-I${EMU_ROOT}/external/qemu/distrib/mini-glib/include \
		-I${EMU_ROOT}/external/qemu \
		-I${EMU_ROOT}/external/qemu/include \
		-I${EMU_ROOT}/external/qemu-android/android-qemu2-glue/config/linux-x86 \
		-I${EMU_ROOT}/external/qemu/objs/build/qemu2-qapi-auto-generated

clean:
	/bin/rm -f fake_linux.o goldfish_pipe_test

fake_linux.o:	fake_linux.c fake_linux.h
	cc ${LINUXINCLUDE} ${KBUILD_CFLAGS} ${KBUILD_CPPFLAGS} \
		-DCONFIG_PHYS_ADDR_T_64BIT -c -g fake_linux.c

fake_qemu.o:	fake_qemu.c
	g++ ${EMUINCLUDE} ${KBUILD_CFLAGS} ${KBUILD_CPLUSPLUS_FLAGS} ${KBUILD_CPPFLAGS} \
		-c -g fake_qemu.c

goldfish_pipe.o:	../goldfish_pipe.c fake_linux.h
	cc ${LINUXINCLUDE} ${KBUILD_CFLAGS} ${KBUILD_CPPFLAGS} -c -g \
	        -DTEST_ENVIRONMENT \
		../goldfish_pipe.c

QEMUOBJS	:= Stream.o Log.o Thread_pthread.o StringFormat.o VmLock.o \
		   LazyInstance.o
# object.o

Stream.o:	${EMU_ROOT}/external/qemu/android/base/files/Stream.cpp
	g++ ${EMUINCLUDE} ${KBUILD_CPLUSPLUS_FLAGS} ${KBUILD_CPPFLAGS} -c -g \
		${EMU_ROOT}/external/qemu/android/base/files/Stream.cpp

Log.o:	${EMU_ROOT}/external/qemu/android/base/Log.cpp
	g++ ${EMUINCLUDE} ${KBUILD_CPLUSPLUS_FLAGS} ${KBUILD_CPPFLAGS} -c -g \
		${EMU_ROOT}/external/qemu/android/base/Log.cpp

Thread_pthread.o:	${EMU_ROOT}/external/qemu/android/base/threads/Thread_pthread.cpp
	g++ ${EMUINCLUDE} ${KBUILD_CPLUSPLUS_FLAGS} ${KBUILD_CPPFLAGS} -c -g \
		${EMU_ROOT}/external/qemu/android/base/threads/Thread_pthread.cpp

StringFormat.o:	${EMU_ROOT}/external/qemu/android/base/StringFormat.cpp
	g++ ${EMUINCLUDE} ${KBUILD_CPLUSPLUS_FLAGS} ${KBUILD_CPPFLAGS} -c -g \
		${EMU_ROOT}/external/qemu/android/base/StringFormat.cpp

VmLock.o:	${EMU_ROOT}/external/qemu/android/emulation/VmLock.cpp
	g++ ${EMUINCLUDE} ${KBUILD_CPLUSPLUS_FLAGS} ${KBUILD_CPPFLAGS} -c -g \
		${EMU_ROOT}/external/qemu/android/emulation/VmLock.cpp

LazyInstance.o:	${EMU_ROOT}/external/qemu/android/base/memory/LazyInstance.cpp
	g++ ${EMUINCLUDE} ${KBUILD_CPLUSPLUS_FLAGS} ${KBUILD_CPPFLAGS} -c -g \
		${EMU_ROOT}/external/qemu/android/base/memory/LazyInstance.cpp

ThreadLooper.o:	${EMU_ROOT}/external/qemu/android/base/async/ThreadLooper.cpp
	g++ ${EMUINCLUDE} ${KBUILD_CPLUSPLUS_FLAGS} ${KBUILD_CPPFLAGS} -c -g \
		${EMU_ROOT}/external/qemu/android/base/async/ThreadLooper.cpp

Looper.o:	${EMU_ROOT}/external/qemu/android/base/async/Looper.cpp
	g++ ${EMUINCLUDE} ${KBUILD_CPLUSPLUS_FLAGS} ${KBUILD_CPPFLAGS} -c -g \
		${EMU_ROOT}/external/qemu/android/base/async/Looper.cpp

#object.o:	${EMU_ROOT}/external/qemu/qom/object.c
#	g++ ${EMUINCLUDE} ${KBUILD_CPLUSPLUS_FLAGS} ${KBUILD_CPPFLAGS} -c -g \
#		${EMU_ROOT}/external/qemu/qom/object.c

# TBD : make a test service?

goldfish_pipe_test:	goldfish_pipe_test.c goldfish_pipe.o \
		fake_linux.o fake_qemu.o ${QEMUOBJS}
	g++ ${LINUXINCLUDE} ${KBUILD_CFLAGS} ${KBUILD_CPPFLAGS} -g \
	        -DTEST_ENVIRONMENT=1 \
		-o goldfish_pipe_test \
		goldfish_pipe_test.c goldfish_pipe.o \
		${QEMUOBJS} \
		${EMU_ROOT}/external/qemu/objs/build/intermediates64/qemu-system-i386/hw/misc/android_pipe.o \
		${EMU_ROOT}/external/qemu/objs/build/intermediates64/android-emu/android/emulation/AndroidPipe.o \
		${EMU_ROOT}/prebuilts/android-emulator-build/qemu-android-deps/linux-x86_64/lib/libglib-2.0.a \
		fake_linux.o fake_qemu.o -lpthread

