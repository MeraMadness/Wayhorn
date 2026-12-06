#!/bin/sh
# prints the gadget picture: see shell/gplugin.c for the format
up=$(cut -d. -f1 /proc/uptime); h=$((up/3600)); m=$((up%3600/60))
echo "text|8|8|114|l|10|1|#ffffff|Uptime"
echo "text|8|30|114|c|16|1|#9fe870|${h}h ${m}m"
echo "bar|8|56|114|8|$(awk 'BEGIN{printf "%.2f", ('$m')/60}')|#59d94a"
