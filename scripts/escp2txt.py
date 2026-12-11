#!/usr/bin/env python3
"""Turn a catemu printer capture into plain text.

Works for the Cat's "Common Printer" setting, which sends Epson ESC/P (FX-80
style) codes. Printing codes (bold, underline, pitch, margins) are dropped;
form feeds become a line of dashes between pages.

    python3 scripts/escp2txt.py capture.prn > capture.txt
"""
import sys

# ESC commands and how many parameter bytes follow the command letter
FIXED = {
    '@': 0, '0': 0, '1': 0, '2': 0, '4': 0, '5': 0, '6': 0, '7': 0, '8': 0, '9': 0,
    '<': 0, '=': 0, '>': 0, '#': 0, 'E': 0, 'F': 0, 'G': 0, 'H': 0, 'M': 0, 'P': 0,
    'g': 0, 'O': 0, 'T': 0, 'j': 1, '3': 1, 'A': 1, 'J': 1, '-': 1, 'W': 1, 'w': 1,
    'l': 1, 'Q': 1, 'N': 1, 'U': 1, 'x': 1, 'S': 1, 'p': 1, '!': 1, 'k': 1, 'R': 1,
    't': 1, 'I': 1, 'i': 1, 's': 1, 'r': 1, 'm': 1, 'a': 1, '/': 1, 'q': 1, 'X': 1,
    '$': 2, '\\': 2, '%': 1, '?': 2, 'f': 2, 'e': 2, 'C': 1, 'b': 0,
}
GRAPHICS = {'K': 1, 'L': 2, 'Y': 2, 'Z': 3, '^': 0}   # n1 n2 then n1+256*n2 columns


def convert(data):
    out, i, n = [], 0, len(data)
    while i < n:
        c = data[i]
        i += 1
        if c == 0x1b and i < n:                     # ESC
            cmd = chr(data[i])
            i += 1
            if cmd == 'C' and i < n and data[i] == 0:
                i += 2                              # ESC C 0 n: page length in inches
            elif cmd in ('D', 'B', 'b'):            # tab stops, NUL-terminated
                while i < n and data[i] != 0:
                    i += 1
                i += 1
            elif cmd == '*' and i + 2 < n:          # ESC * m n1 n2 graphics
                cols = data[i + 1] + 256 * data[i + 2]
                i += 3 + cols
            elif cmd in GRAPHICS and i + 1 < n:
                cols = data[i] + 256 * data[i + 1]
                i += 2 + cols * (3 if cmd == '^' else 1)
            elif cmd == '&' and i + 2 < n:          # download characters: skip the lot
                return ''.join(out) + '\n[download characters not decoded]\n'
            else:
                i += FIXED.get(cmd, 0)
        elif c == 0x0d:
            if i < n and data[i] != 0x0a:
                out.append('\r')                    # overstrike: rare, keep as CR
        elif c == 0x0a:
            out.append('\n')
        elif c == 0x0c:
            out.append('\n' + '-' * 72 + '\n')
        elif c == 0x09:
            out.append('\t')
        elif c == 0x08:
            if out and out[-1] not in '\n':
                out.pop()
        elif 0x20 <= c < 0x7f:
            out.append(chr(c))
        elif c >= 0xa0:
            out.append(bytes([c]).decode('latin-1'))
        # other control codes (SO, SI, DC2, DC4, ...) only change the type style
    return ''.join(out)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with open(sys.argv[1], 'rb') as f:
        sys.stdout.write(convert(f.read()))


if __name__ == '__main__':
    main()
