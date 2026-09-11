# IPSwitch Makefile (MinGW-w64)
# Build: mingw32-make
# Clean: mingw32-make clean

CXX      = g++
WINDRES  = windres
TARGET   = IPSwitch.exe

CXXFLAGS = -std=c++17 -Wall -Wextra -O2 -municode -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00
LDFLAGS  = -static -mwindows -municode -liphlpapi -lws2_32 -lcomctl32 -lshell32 -lole32 -loleaut32 -lwbemuuid

SOURCES  = main.cpp network.cpp
OBJECTS  = main.o network.o resource.o

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CXX) $(OBJECTS) -o $@ $(LDFLAGS)

main.o: main.cpp network.h resource.h
	$(CXX) $(CXXFLAGS) -c main.cpp -o main.o

network.o: network.cpp network.h
	$(CXX) $(CXXFLAGS) -c network.cpp -o network.o

resource.o: resource.rc app.manifest resource.h app.ico
	$(WINDRES) resource.rc -o resource.o

clean:
	del /Q $(OBJECTS) $(TARGET) 2>nul

.PHONY: all clean
