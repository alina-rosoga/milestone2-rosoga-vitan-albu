# =============================================================================
# PCD T31 - Makefile (Milestone 2)
# =============================================================================
# Build mixed C/C++ (Librosa-cpp este header-only C++ cu Eigen3).
# Linkam totul cu g++ pentru a rezolva simbolurile C++.
# =============================================================================

CC      = gcc
CXX     = g++

# Flag-uri comune
COMMON_FLAGS  = -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
                -Iinclude -I$(HOME)/.local/include -I/usr/include/eigen3 \
                -D_POSIX_C_SOURCE=200809L

CFLAGS   = $(COMMON_FLAGS) -std=c11   -Wstrict-prototypes -Wmissing-prototypes
CXXFLAGS = $(COMMON_FLAGS) -std=c++14

DEBUG ?= 0
ifeq ($(DEBUG),1)
    CFLAGS   += -g -O0 -DDEBUG
    CXXFLAGS += -g -O0 -DDEBUG
else
    CFLAGS   += -O2 -DNDEBUG
    CXXFLAGS += -O2 -DNDEBUG
endif

# Librarii
LIB_GSOAP   = -lgsoap
LIB_CFG     = -lconfig
LIB_PTHREAD = -lpthread
LIB_M       = -lm

# Sursele generate de soapcpp2
SOAP_GEN_SRCS = src/soapC.c src/soapServer.c src/soapClient.c

# Modulele server-side comune
SERVER_OBJS = src/server.o src/soapds.o src/processing.o src/config_loader.o \
              src/jobqueue.o src/inotifyds.o src/soapC.o src/soapServer.o

ADMIN_OBJS  = src/admin_client.o src/soapC.o src/soapClient.o
REMOTE_OBJS = src/remote_client.o src/soapC.o src/soapClient.o

# Server TCP raw cu poll() (INET brut, fara gSOAP)
INETDS_OBJS  = src/inetds2.o src/processing.o src/config_loader.o

# Client TCP raw cu opcode-uri (spectrograma + upload + download)
INETSAMPLE_OBJS = src/inetsample2.o

# Demo M1 (compatibilitate retroactiva)
DEMO_OBJS   = src/demo_milestone1.o src/processing.o src/config_loader.o

# Tinte
TARGETS = serverds admin_client remote_client inetds2 inetsample2 demo_milestone1

all: dirs soap_gen $(TARGETS)

dirs:
	@mkdir -p input output

# =============================================================================
# Reguli specifice
# =============================================================================

serverds: $(SERVER_OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LIB_GSOAP) $(LIB_CFG) $(LIB_PTHREAD) $(LIB_M)

admin_client: $(ADMIN_OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LIB_GSOAP) $(LIB_M)

remote_client: $(REMOTE_OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LIB_GSOAP) $(LIB_M)

inetds2: $(INETDS_OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LIB_CFG) $(LIB_PTHREAD) $(LIB_M)

inetsample2: $(INETSAMPLE_OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LIB_M)

demo_milestone1: $(DEMO_OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LIB_CFG) $(LIB_M)

# =============================================================================
# Compilare obiecte
# =============================================================================

src/%.o: src/%.c
	$(CC) $(CFLAGS) -c -o $@ $<

src/%.o: src/%.cpp
	$(CXX) $(CXXFLAGS) -c -o $@ $<

# =============================================================================
# Generare cod gSOAP din proto.h
# =============================================================================

soap_gen: include/proto.h
	soapcpp2 -c -w -Iinclude include/proto.h -d src/
	@cp src/ServiciulVideoSpectrograma.nsmap include/proto.nsmap 2>/dev/null || true
	@cp src/soapH.h include/soapH.h 2>/dev/null || true
	@rm -f src/ServiciulVideoSpectrograma.*.xml src/*.wsdl src/*.xsd 2>/dev/null

# =============================================================================
# Test si curatare
# =============================================================================

test: all
	./test_milestone2.sh

clean:
	rm -f src/*.o $(TARGETS)
	rm -f input/* output/*.bin output/*.png 2>/dev/null || true

distclean: clean
	rm -f src/soapC.c src/soapServer.c src/soapClient.c
	rm -f src/soapServerLib.c src/soapClientLib.c
	rm -f src/soapH.h src/soapStub.h src/ServiciulVideoSpectrograma.nsmap
	rm -f include/soapH.h include/proto.nsmap
	rm -f src/ServiciulVideoSpectrograma.*.xml src/*.wsdl src/*.xsd

.PHONY: all dirs soap_gen test clean distclean
