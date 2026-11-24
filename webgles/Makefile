.PHONY: install

INSTALL_PREFIX ?= /opt/cheerp
CHEERP_PREFIX ?= /opt/cheerp

all: genericjs/libGLESv2.bc asmjs/libGLESv2.bc

%/libGLESv2.bc: %/webgles.bc %/webglesutils.bc
	${CHEERP_PREFIX}/bin/llvm-link -o $@ $^

genericjs/%.bc: %.cpp
	mkdir -p genericjs
	${CHEERP_PREFIX}/bin/clang++ ${CXXFLAGS} -c $^ -o $@ -target cheerp -O3

asmjs/%.bc: %.cpp
	mkdir -p asmjs
	${CHEERP_PREFIX}/bin/clang++ ${CXXFLAGS} -c $^ -o $@ -target cheerp-wasm -O3

install_headers: webgles.h gl2.h
	mkdir -p ${INSTALL_PREFIX}/include/GLES2/
	cp -v $^ ${INSTALL_PREFIX}/include/GLES2/

install_lib: genericjs/libGLESv2.bc asmjs/libGLESv2.bc
	mkdir -p ${INSTALL_PREFIX}/lib/genericjs ${INSTALL_PREFIX}/lib/asmjs
	cp -v genericjs/libGLESv2.bc ${INSTALL_PREFIX}/lib/genericjs/
	cp -v asmjs/libGLESv2.bc ${INSTALL_PREFIX}/lib/asmjs/

install: install_headers install_lib

clean:
	rm -rfv genericjs asmjs
