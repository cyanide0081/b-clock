#!/bin/sh
FLAGS="-std=c99 -Wall -Wextra -pedantic -D_POSIX_C_SOURCE=200809L"
CC="cc"

$CC -o server server.c $FLAGS
$CC -o client client.c $FLAGS
