CC      = cc
CFLAGS  = -O2 -Wall -Wextra -std=c11 -D_GNU_SOURCE
SRC     = src/json.c src/http.c src/main.c
BIN     = openai-proxy

all: $(BIN)

$(BIN): $(SRC) src/json.h src/http.h
	$(CC) $(CFLAGS) -o $(BIN) $(SRC)

clean:
	rm -f $(BIN)

run: $(BIN)
	./$(BIN) 8081 server.local 8080
