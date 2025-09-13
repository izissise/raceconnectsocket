#!/usr/bin/env make
# Sensible Makefile defaults, inspired from
# https://tech.davis-hansson.com/p/make/

SHELL := bash
.SHELLFLAGS := -eu -o pipefail -c
.ONESHELL: # run shell commands as one single shell session
.DELETE_ON_ERROR: # target file deleted on error, guards against broken files
.SUFFIXES: # delete the default suffixes, same as `--no-builtin-rules`
LOCAL_MAKEFILE := $(lastword $(MAKEFILE_LIST))
LOCAL_MAKEFLAGS = --warn-undefined-variables --no-print-directory --no-builtin-rules
MAKEFLAGS += $(LOCAL_MAKEFLAGS)
# no arguments to sub-make
unexport MAKEFLAGS MFLAGS

.DEFAULT_GOAL := help
.PHONY: $(.PHONY) help

## Cosmo version
COSMO_VERSION ?= 4.0.2

## Binary output name
BIN ?= $(notdir $(CURDIR))

# https://marmelab.com/blog/2016/02/29/auto-documented-makefile.html
help: ## Autoprint this help screen
	@printf '%s%b%s%b%s\n' '--------------------------------------- ' '\033[31m' 'TARGETS' '\033[39m' ' ---------------------------------------------------'
	@grep -hE '^[a-zA-Z_-]+:.*?## .*$$' $(MAKEFILE_LIST) | sort -u | awk -v target_ml=56 'BEGIN {FS = ":.*?## "}; {printf "\033[36m%-" target_ml "s\033[39m %s\n", $$1, $$2}' | awk '{print NR%2 ? $$0 : "\033[48;5;236m" $$0 "\033[49m" }'
	@printf '%s%b%s%b%s\n' '--------------------------------------- ' '\033[31m' 'OPTIONS' '\033[39m' ' -----------------------------------------------------'
	@awk '/^##.*$$/,/\?=/ { if ($$0 ~ /\?=/) { printf "%s %s\n", $$0, comm } }; { comm=$$0 }' $(MAKEFILE_LIST) | sort -u | awk -v key_ml=23 -v value_ml=32 'BEGIN {FS = "(?| )=| ## "}; { val=$$2; val_len=length(val); if (val_len > value_ml) { mid = int(value_ml / 2); val=sprintf("%s...%s", substr(val, 0, mid), substr(val, val_len - mid + 4, val_len)); } printf "\033[36m%-" key_ml "s\033[39m=\033[35m%-" value_ml "s\033[39m %s\n", $$1, val, $$3}' | awk '{print NR%2 ? $$0 : "\033[48;5;236m" $$0 "\033[49m"  }'

pretty.h:
	@set -eux \
		&& curl -sSfL "https://github.com/aartaka/pretty.c/raw/refs/heads/master/pretty.h" -o $@

download-prettyh: pretty.h ## Download pretty.h

cosmocc/bin/make:
	@set -eux \
		&& mkdir -p cosmocc \
		&& curl -sSfL "https://github.com/jart/cosmopolitan/releases/download/$(COSMO_VERSION)/cosmocc-$(COSMO_VERSION).zip" -o cosmocc/cosmocc.zip \
		&& unzip cosmocc/cosmocc.zip -d cosmocc \
		&& rm cosmocc/cosmocc.zip \
		&& printf '%s\n' 'Signature: 8a477f597d28d172789f06886806bc55' > cosmocc/CACHEDIR.TAG

download-cosmocc: cosmocc/bin/make ## Download cosmopolitan libc

compile_commands.json: $(LOCAL_MAKEFILE)
	@printf '%s\n' '[]' > $@

\.clangd: $(LOCAL_MAKEFILE)
	@printf 'CompileFlags:\n\tAdd:\n\t\t- "-isystem%s"\n\t\t- "-include %s"\n' 'cosmocc/include' 'libc/c.inc' > $@

# https://github.com/clangd/clangd/issues/1038#issuecomment-2614169354
dev: compile_commands.json \.clangd ## Setup dev environment

deps: download-cosmocc download-prettyh ## Build/Download dependencies

$(BIN): deps
	@set -eux \
		&& cosmocc/bin/cosmocc -mcosmo -std=c11 -Wall -Wextra -Winit-self -O2 -pipe -o $(BIN) main.c

build: $(BIN) ## Build

clean: ## Clean build artifacts
	@set -eux \
		&& rm -rf .clangd compile_commands.json pretty.h cosmocc \
		&& git clean -fdx
