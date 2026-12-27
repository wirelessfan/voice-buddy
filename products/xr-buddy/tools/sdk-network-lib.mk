# Build one vendor SDK module into an isolated output directory. Run from that
# module's directory, with ROOT_PATH, CC_DIR, SDK_MODULE, VB_LIB_OUT and DEPS=
# on the command line. No vendor source/archive is modified.
include $(SDK_MODULE)/Makefile
.DEFAULT_GOAL := vb-library
vb_obj = $(VB_LIB_OUT)/obj/$(subst /,_,$(1)).o
VB_OBJECTS := $(foreach src,$(SRCS),$(call vb_obj,$(src)))
define vb_sdk_compile
$(call vb_obj,$(1)): $(firstword $(wildcard $(1).c $(1).S $(1).s))
	@mkdir -p $$(dir $$@)
	@$$(CC) $$(CC_FLAGS) $$(CC_SYMBOLS) -D_WINSOCKAPI_ -Wno-error=stringop-truncation -Wno-error=address-of-packed-member -Wno-error=misleading-indentation -Wno-error=format -std=gnu99 $$(INCLUDE_PATHS) -MMD -MP -o $$@ $$<
endef
$(foreach src,$(SRCS),$(eval $(call vb_sdk_compile,$(src))))
VB_LIBRARY := $(VB_LIB_OUT)/$(notdir $(LIBS))
.PHONY: vb-library
vb-library: $(VB_LIBRARY)
$(VB_LIBRARY): $(VB_OBJECTS)
	@$(AR) crs $@ $^
-include $(VB_OBJECTS:.o=.d)
