#!/usr/bin/env python3
"""Turn the WCN3990 Bluetooth firmware into a local XNU patch.

    tools/bt_fw_patch.py crbtfw21.tlv crnv21.bin OUT.patch

The two files come from the phone's own stock ROM (bluetooth partition,
BTFM.bin, directory image/). They are Qualcomm's and are not committed: the
patch this writes goes only into the build tree's patches directory, where it
adds bsd/dev/lavender_bt_fw.h next to lavender_bt.c.
"""

import sys


def array(name, data):
    rows = [
        "\t" + " ".join("0x%02x," % b for b in data[i:i + 12])
        for i in range(0, len(data), 12)
    ]
    return ["static const uint8_t %s[%u] = {" % (name, len(data))] + rows + ["};"]


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    with open(sys.argv[1], "rb") as f:
        rampatch = f.read()
    with open(sys.argv[2], "rb") as f:
        nvm = f.read()
    # TLV header: low byte = type (1 patch, 4 NVM container), rest = length.
    if rampatch[0] != 1 or nvm[0] != 4:
        sys.exit("not a rampatch and an NVM file")
    lines = array("lav_bt_rampatch", rampatch) + array("lav_bt_nvm", nvm)
    with open(sys.argv[3], "w", newline="\n") as f:
        f.write("diff --git a/bsd/dev/lavender_bt_fw.h b/bsd/dev/lavender_bt_fw.h\n")
        f.write("new file mode 100644\n--- /dev/null\n+++ b/bsd/dev/lavender_bt_fw.h\n")
        f.write("@@ -0,0 +1,%u @@\n" % len(lines))
        f.writelines("+" + line + "\n" for line in lines)


if __name__ == "__main__":
    main()
