# Host build for the bit-exactness, decoder and soak tests.
#
# Compiles the vendored ns-cmsis-nn generic-C kernel paths (no MVE) together
# with the generated model and the executor, so Phase 2 acceptance can be
# checked without target hardware. The same sources build for target via the
# project CMake; this Makefile exists so `make -C microzip/tests/host` is one
# command with no toolchain setup.

MZ    := ../..
REPO  := $(MZ)/..
NN    := $(REPO)/modules/ns-cmsis-nn

CFLAGS := -std=c11 -O2 -g -Wall -Wextra -Wno-unused-parameter \
          -I$(NN)/Include -I$(MZ)/src/executor -I$(MZ)/src/model \
          -I$(MZ)/src/frontend -I$(MZ)/src/decoder -I$(MZ)/src/app \
          -I$(MZ)/test_vectors \
          -DMZ_TEST_HOOKS=1

NN_SRC := $(wildcard $(NN)/Source/SVDFunctions/*.c) \
          $(wildcard $(NN)/Source/FullyConnectedFunctions/*.c) \
          $(wildcard $(NN)/Source/ConvolutionFunctions/*.c) \
          $(wildcard $(NN)/Source/ActivationFunctions/*.c) \
          $(wildcard $(NN)/Source/BasicMathFunctions/*.c) \
          $(wildcard $(NN)/Source/NNSupportFunctions/*.c) \
          $(wildcard $(NN)/Source/ReshapeFunctions/*.c)

MZ_SRC := $(MZ)/src/model/model_weights.c $(MZ)/src/model/model_graph.c \
          $(MZ)/src/executor/executor.c

DEC_SRC := $(MZ)/src/decoder/prefix_beam.c $(MZ)/src/decoder/tokenizer.c

FE_SRC := $(MZ)/src/frontend/frontend.c $(MZ)/src/frontend/frontend_tables.c

BUILD := build

all: $(BUILD)/test_golden $(BUILD)/test_frontend $(BUILD)/test_stream $(BUILD)/test_kws \
     $(BUILD)/test_weight_sums $(BUILD)/test_app

$(BUILD)/test_golden: test_golden.c $(MZ_SRC) $(NN_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^ -lm

$(BUILD)/test_decoder: test_decoder.c $(DEC_SRC) $(FE_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^ -lm

$(BUILD)/test_frontend: test_frontend.c $(FE_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^ -lm

$(BUILD)/test_stream: test_stream.c $(MZ_SRC) $(DEC_SRC) $(NN_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^ -lm

$(BUILD)/test_kws: test_kws.c $(MZ)/src/decoder/kws.c $(MZ)/src/decoder/tokenizer.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^ -lm

$(BUILD)/test_app: test_app.c $(MZ)/src/app/microzip_app.c $(MZ_SRC) $(DEC_SRC) $(FE_SRC) \
                   $(NN_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^ -lm

# No kernels: this one checks the buffers the Helium kernels read, which the
# host's C kernels ignore by construction.
$(BUILD)/test_weight_sums: test_weight_sums.c $(MZ)/src/model/model_weights.c \
                           $(MZ)/src/model/model_graph.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^ -lm

$(BUILD):
	mkdir -p $(BUILD)

check: all
	$(BUILD)/test_frontend
	$(BUILD)/test_weight_sums
	$(BUILD)/test_golden
	$(BUILD)/test_stream
	$(BUILD)/test_app
	$(BUILD)/test_kws

clean:
	rm -rf $(BUILD)

.PHONY: all check clean
