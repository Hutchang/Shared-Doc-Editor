# TODO: make sure the rules for server client and markdown filled!
CC       := gcc
SRCDIR   := source
LIBDIR   := libs
CFLAGS   := -pthread -I$(LIBDIR)

TARGETS  := server client
OBJS     := server.o client.o markdown.o

.PHONY: all clean

all: $(TARGETS)

server: server.o markdown.o
	$(CC) $(CFLAGS) -o $@ $^

client: client.o markdown.o
	$(CC) $(CFLAGS) -o $@ $^

# build any .o from source/.c, knowing we need the public headers
%.o: $(SRCDIR)/%.c $(LIBDIR)/markdown.h $(LIBDIR)/document.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGETS)


