CXX ?= c++
CPPFLAGS ?= -I.
CXXFLAGS ?= -std=c++17 -O2 -g -Wall -Wextra -Wpedantic
LDFLAGS ?=

SOURCES = page.cpp db.cpp buf.cpp heapfile.cpp btree.cpp catalog.cpp parser/parser.cpp query.cpp
OBJECTS = $(SOURCES:%.cpp=build/%.o)

.PHONY: all test clean sanitize
all: arc

arc: $(OBJECTS) build/main.o
	$(CXX) $(CXXFLAGS) $^ $(LDFLAGS) -o $@

build/test_arc: $(OBJECTS) build/tests/tests.o
	$(CXX) $(CXXFLAGS) $^ $(LDFLAGS) -o $@

build/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

test: arc build/test_arc
	./build/test_arc
	sh tests/cli.sh ./arc

sanitize:
	$(MAKE) clean
	$(MAKE) test CXXFLAGS='-std=c++17 -O1 -g -Wall -Wextra -Wpedantic -fsanitize=address,undefined -fno-omit-frame-pointer' LDFLAGS='-fsanitize=address,undefined'

clean:
	rm -rf build arc

-include $(OBJECTS:.o=.d) build/main.d build/tests/tests.d
