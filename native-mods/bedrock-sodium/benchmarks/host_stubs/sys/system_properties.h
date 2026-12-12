// Host stand-in for Android's <sys/system_properties.h>: no property is set.
#pragma once

#define PROP_VALUE_MAX 92

inline int __system_property_get(const char *, char *value) {
    value[0] = '\0';
    return 0;
}
