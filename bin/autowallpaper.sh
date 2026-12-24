WALLPAPER_DIR="$HOME/.local/share/backgrounds"

while true; do
    wallpaper=$(find "$WALLPAPER_DIR" -type f \( -iname "*.jpg" -o -iname "*.jpeg" -o -iname "*.png" -o -iname "*.webp" \) | shuf -n 1)

    [ -n "$wallpaper" ] && feh --bg-fill "$wallpaper"

    sleep 5
done
