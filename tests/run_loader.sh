#!/bin/sh
# Loader check: every sample book and generated fixture opens and every chapter loads, under ASan.
set -e
mkdir -p build/fx
printf 'Mi libro\n\nCAP\303\215TULO 1\n\nEra una vez un caf\351 en Espa\361a, \277qu\351 tal?\nsegunda l\355nea.\n\nOtro.\n\nCAP\303\215TULO 2\n\nFin.\n' > build/fx/latin.txt
printf '# Title\n\nSome *italic* and **bold** text\nwrapped.\n\n- item one\n- item two\n\n---\n\n## Part B\n\n> quoted line\n' > build/fx/notes.md
cat > build/fx/b.fb2 <<'E'
<?xml version="1.0" encoding="utf-8"?>
<FictionBook><description><title-info><book-title>Libro FB2</book-title></title-info></description>
<body><title><p>Libro FB2</p></title>
<section><title><p>Primero</p></title><p>Hola <emphasis>mundo</emphasis> &amp; <strong>todos</strong>.</p><empty-line/></section>
<section><title><p>Segundo</p></title><p>Adiós.</p></section></body>
<body name="notes"><section><p>nota</p></section></body><binary id="x">AAAA</binary></FictionBook>
E
printf '<html><head><title>Web Book</title></head><body><h1>One</h1><p>First &mdash; &#8220;q&#8221;.</p><hr/><h2>Two</h2><p>Second<br/>line</p></body></html>' > build/fx/h.html
fail=0
for f in books/* build/fx/* ../eVenture/example.cyoa; do
    [ -f "$f" ] || continue
    case "$f" in *.cbz|*.cbr) continue;; esac   # comics are opened by comic.c
    if out=$(./build/dump "$f" 2>&1) && ! echo "$out" | grep -q "FAIL\|ERROR"; then
        echo "ok   $f ($(echo "$out" | grep '^chapters' ) / $(echo "$out" | grep '^text'))"
    else
        echo "FAIL $f"; echo "$out" | tail -5; fail=1
    fi
done
exit $fail
