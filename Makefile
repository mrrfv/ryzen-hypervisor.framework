# Top-level build. Run on a Mac with the Xcode command line tools.
#
#   make test     host-side unit tests; work on any Mac (arm64 or x86_64) with a C/C++ compiler
#   make tools    build/rhv-info, build/hvf-smoke (x86_64, run under Rosetta on Apple Silicon)
#   make kext     build/RyzenHV.kext   (see kext/Makefile)
#   make all      tools + kext
#   make clean

BUILD := build
CC    ?= cc
CXX   ?= c++

.PHONY: all test tools kext clean

all: tools kext

$(BUILD):
	mkdir -p $(BUILD)

test: | $(BUILD)
	$(CC) -Wall -Wextra -Werror -o $(BUILD)/host_test tests/host_test.c
	$(BUILD)/host_test
	$(CXX) -std=c++17 -Wall -Wextra -Werror -o $(BUILD)/vmcb_layout tests/vmcb_layout.cpp
	$(BUILD)/vmcb_layout
	$(CXX) -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -g -o $(BUILD)/npt_test tests/npt_test.cpp
	$(BUILD)/npt_test
	$(CXX) -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -g -o $(BUILD)/vmx_map_test tests/vmx_map_test.cpp
	$(BUILD)/vmx_map_test
	$(CXX) -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -g -o $(BUILD)/vmcs_state_test tests/vmcs_state_test.cpp
	$(BUILD)/vmcs_state_test
	$(CXX) -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -g -o $(BUILD)/msr_map_test tests/msr_map_test.cpp
	$(BUILD)/msr_map_test
	$(CXX) -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I kext/Source -o $(BUILD)/guest_mem_test tests/guest_mem_test.cpp
	$(BUILD)/guest_mem_test
	@if [ "$$(uname -m)" = x86_64 ]; then \
		$(CXX) -arch x86_64 -std=c++17 -Wall -Wextra -Werror -mavx2 -fsanitize=address,undefined -g -o $(BUILD)/fpu_state_test tests/fpu_state_test.cpp && \
		$(BUILD)/fpu_state_test; \
	else \
		echo "fpu_state_test: skipped (needs x86_64)"; \
	fi

tools: | $(BUILD)
	$(CC) -arch x86_64 -Wall -Wextra -O2 -o $(BUILD)/rhv-info tools/rhv-info/main.c \
		-framework IOKit -framework CoreFoundation
	$(CC) -arch x86_64 -Wall -Wextra -Wno-nullability-completeness -O2 -o $(BUILD)/hvf-smoke tools/hvf-smoke/main.c \
		-framework Hypervisor
	codesign -s - --force --entitlements tools/hvf-smoke/hypervisor.entitlements $(BUILD)/hvf-smoke

kext:
	$(MAKE) -C kext

clean:
	rm -rf $(BUILD)
