#!/bin/bash
set -e
convert -size 1536x1536 gradient:'#1068db-#080f31' -fill '#41bfff' -draw 'circle 1260,164 1360,164' -blur 0x160 -fill '#ffffff' -draw 'roundrectangle 305,411 494,1014 32,32 roundrectangle 554,320 743,1014 32,32 polygon 790,467 980,400 1181,948 991,1015 roundrectangle 211,1090 1325,1168 32,32' -resize 512x512 -depth 8 PNG24:shelf-icon.png
