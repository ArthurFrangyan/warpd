CC=cl.exe
#CC=x86_64-w64-mingw32-g++
CXXFLAGS+=/DWINDOWS /std:c++17
OBJFILES=src/config.obj src/daemon.obj src/grid.obj src/grid_drw.obj src/hint.obj src/histfile.obj src/history.obj src/input.obj src/mode-loop.obj src/mouse.obj src/normal.obj src/screen.obj src/scroll.obj src/windows/main.obj src/windows/stubs.obj src/platform/windows/windows.obj src/platform/windows/winscreen.obj src/platform/windows/filemon.obj

# All files are already .obj files for Visual Studio

%.obj: %.c
	$(CC) /c /Fo:$@ $<
%.obj: %.cpp
	$(CC) /c /Fo:$@ $<

all: $(OBJFILES)
	-mkdir bin
	$(CC) /Fe:bin/warpd.exe $(OBJFILES) src/windows/icon.res user32.lib gdi32.lib shell32.lib
	#$(CC) /Fe:bin/warpd.exe $(OBJFILES) user32.lib gdi32.lib
clean:
	-del /q $(OBJFILES)
	-rmdir /s /q bin
