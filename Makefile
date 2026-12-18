CC       ?= gcc
CFLAGS   ?= -O2 -Wall -Wextra -shared -fPIC
LIB_NAME := libVkLayer_vmware_spv_fix.so
LIB_DIR  := $(HOME)/.local/lib/vmware-spv-fix
ICD_DIR  := $(HOME)/.local/share/vulkan/implicit_layer.d
MANIFEST := VkLayer_vmware_spv_fix.json

.PHONY: all install uninstall clean

all: $(LIB_NAME)

$(LIB_NAME): vk_layer_spv_fix.c
	$(CC) $(CFLAGS) $< -o $@

install: $(LIB_NAME)
	install -d $(LIB_DIR) $(ICD_DIR)
	install -m 755 $(LIB_NAME) $(LIB_DIR)/$(LIB_NAME)
	sed 's|@LIB_PATH@|$(LIB_DIR)/$(LIB_NAME)|g' $(MANIFEST).in > $(ICD_DIR)/$(MANIFEST)

uninstall:
	rm -f $(LIB_DIR)/$(LIB_NAME) $(ICD_DIR)/$(MANIFEST)

clean:
	rm -f $(LIB_NAME)
