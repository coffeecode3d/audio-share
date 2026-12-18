CXX ?= g++
PKGS := gtk4 libadwaita-1

CPPFLAGS += $(shell pkg-config --cflags $(PKGS)) -I../src
CXXFLAGS += -std=c++17 -O2 -Wall -Wextra -pthread
LDLIBS += $(shell pkg-config --libs $(PKGS)) -pthread -ldl

SOURCES := main.cpp client_controller.cpp ../src/net_client.cpp ../src/player.cpp ../src/protocol.cpp
HEADERS := client_controller.hpp $(wildcard ../src/*.hpp)

.PHONY: all clean install

all: audio-share-gui

audio-share-gui: $(SOURCES) $(HEADERS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -o $@ $(SOURCES) $(LDLIBS)

install: audio-share-gui
	install -Dm755 audio-share-gui $(DESTDIR)/usr/bin/audio-share-gui
	install -Dm644 audio-share.desktop $(DESTDIR)/usr/share/applications/audio-share.desktop
	install -Dm644 audio-share.svg $(DESTDIR)/usr/share/icons/hicolor/scalable/apps/audio-share.svg

clean:
	rm -f audio-share-gui
