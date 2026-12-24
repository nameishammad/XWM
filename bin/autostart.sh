#!/bin/bash
dunst &
picom &
waypaper --restore &
# ./.config/polybar/launch.sh --cuts &
./wm/bottom/my_dock &
./wm/bottom/bottom/my_m_dock &
#my_dock &
#livepaper-gui --restore &
/usr/lib/polkit-gnome/polkit-gnome-authentication-agent-1 &
#xset s 25 0
#xss-lock -- i3lock -n -c 000000 &
xset s 300 0
#xset s 25 0
xss-lock -- ~/.bin/i3lock.sh &
