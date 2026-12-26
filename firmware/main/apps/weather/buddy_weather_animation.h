#pragma once
#include "buddy_mascot.h"

/* Match every weather condition to its dedicated mascot scene. */
#define BUDDY_WEATHER_ANIMATION(code,day) \
    ((code)==95 || (code)==96 || (code)==97 || (code)==99 ? BUDDY_MASCOT_STORM : \
     (code)==71 || (code)==73 || (code)==75 || (code)==77 || (code)==85 || (code)==86 ? BUDDY_MASCOT_SNOWY : \
     ((code)==51 || (code)==53 || (code)==55 || (code)==56 || (code)==57 || \
      (code)==61 || (code)==63 || (code)==65 || (code)==66 || (code)==67 || \
      (code)==80 || (code)==81 || (code)==82) ? BUDDY_MASCOT_RAINY : \
     ((code)==0 || (code)==1) && !(day) ? BUDDY_MASCOT_NIGHT : \
     ((code)==0 || (code)==1) && (day) ? BUDDY_MASCOT_SUNNY : \
     ((code)==2 || (code)==3 || (code)==45 || (code)==48) ? BUDDY_MASCOT_CLOUDY : \
        BUDDY_MASCOT_IDLE)
