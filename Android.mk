LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE := realtimeworld64
LOCAL_SRC_FILES := main.cpp include/mod/logger.cpp include/mod/config.cpp include/mod/flogger.cpp
LOCAL_C_INCLUDES := $(LOCAL_PATH)/include
LOCAL_CPPFLAGS += -std=c++17 -O2 -fexceptions -frtti -fvisibility=hidden -fvisibility-inlines-hidden
LOCAL_LDLIBS += -llog
include $(BUILD_SHARED_LIBRARY)
