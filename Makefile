# Convenience wrapper around CMake + Ninja. `make` builds, `make test` runs
# every test, `make bench` reproduces RESULTS.md (synthetic data only; see
# scripts/fetch_itch.sh for the real NASDAQ sample).
BUILD ?= build
DATA  ?= $(HOME)/.cache/spo26/datasets/n2
.PHONY: all configure build test bench bench-decoder bench-book bench-ring demo replay-test plot clean

all: build
configure:
	cmake -S . -B $(BUILD) -G Ninja -DCMAKE_BUILD_TYPE=Release
build: configure
	ninja -C $(BUILD)
test: build
	./$(BUILD)/unit_tests
	./$(BUILD)/prop_tests
	./scripts/replay_test.sh ./$(BUILD)/tcreplay
$(DATA)/synthetic_20M.itch: build
	mkdir -p $(DATA)
	./$(BUILD)/gen_itch --out $@ --msgs 20000000 --symbols 256 --seed 42
bench-decoder: $(DATA)/synthetic_20M.itch
	./$(BUILD)/bench_decoder $(DATA)/synthetic_20M.itch --runs 5 --json results/decoder_synthetic.json
	@if [ -f $(DATA)/01302019.NASDAQ_ITCH50.prefix.itch ]; then ./$(BUILD)/bench_decoder $(DATA)/01302019.NASDAQ_ITCH50.prefix.itch --runs 5 --json results/decoder_real.json; fi
bench-book: build
	./$(BUILD)/bench_book --orders 10000000 --runs 3 --csv results/book_latency_hist.csv --json results/book.json
bench-ring: build
	./$(BUILD)/bench_ring --runs 5 --json results/ring.json
demo: build
	./$(BUILD)/feed_demo --msgs 2000000 --rate 1000000 --drop-permille 5
replay-test: build
	./scripts/replay_test.sh ./$(BUILD)/tcreplay
bench: bench-decoder bench-ring bench-book demo plot
plot:
	uv run --python 3.12 --no-project scripts/plot_hist.py results/book_latency_hist.csv results/book_latency_hist_block16.csv results/book_latency.svg
clean:
	rm -rf $(BUILD)
