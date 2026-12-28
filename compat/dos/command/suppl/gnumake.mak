CFG_DEPENDENCIES = makefile.mak

TOP=..
include $(TOP)/gnuconf.mak

all : src/$(CFG)

src/$(CFG) : $(CFG)
	$(CP) $(CFG) src

clean :
	clnsuppl.bat
