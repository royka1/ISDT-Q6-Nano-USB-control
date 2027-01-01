CXX ?= g++
CXXFLAGS += -std=c++20 -O2 -Wall -Wextra -Wpedantic
QT := $(shell pkg-config --cflags --libs Qt6Widgets)
../Q6-Control: main.cpp program.h history.h plans.h protocol.h usb.h transport_test.h
	$(CXX) $(CXXFLAGS) main.cpp -o $@ $(QT)
check: ../Q6-Control
	QT_QPA_PLATFORM=offscreen ../Q6-Control --self-test
.PHONY: check

Q6_PYTHON ?= $(if $(wildcard $(HOME)/.local/share/rea-tools/pwntools-venv/bin/python),$(HOME)/.local/share/rea-tools/pwntools-venv/bin/python,python3)
lab-check: check
	"$(Q6_PYTHON)" -B extension/build.py
	"$(Q6_PYTHON)" -B extension/emulate.py
	cd .. && Q6_PYTHON="$(Q6_PYTHON)" ./Q6-Control --lab-test
.PHONY: lab-check

# Offline tests for ../flash-firmware.py against a simulated charger
flash-check:
	python3 -B test_flash.py
.PHONY: flash-check
