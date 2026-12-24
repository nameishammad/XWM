
#!/bin/sh

# Colors
BLANK='#00000000'
CLEAR='#1e1e2e66'
GREEN='#2BCB3A'
TEXT='#cdd6f4'
WRONG='#f38ba8'
VERIFYING='#a6e3a1'

exec i3lock \
    --insidever-color="$CLEAR" \
    --ringver-color="$VERIFYING" \
    \
    --insidewrong-color='#f38ba855' \
    --ringwrong-color="$WRONG" \
    \
    --inside-color="$CLEAR" \
    --ring-color="$GREEN" \
    --line-color="$BLANK" \
    --separator-color="$BLANK" \
    \
    --verif-color="$TEXT" \
    --wrong-color="$WRONG" \
    --time-color="$TEXT" \
    --date-color="$TEXT" \
    --layout-color="$TEXT" \
    --keyhl-color='#89b4fa' \
    --bshl-color="$WRONG" \
    \
    --screen 1 \
    --blur 5 \
    --clock \
    --indicator \
    --radius=110 \
    --ring-width=8 \
    --time-str="%I:%M:%S" \
    --date-str="%A, %Y-%m-%d" \
    --keylayout 1 \
    -f -n

