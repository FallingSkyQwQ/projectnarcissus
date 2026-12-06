# SPDX-License-Identifier: GPL-3.0-only
# Never a Qt/native application or game. A denied wrapper must not invoke this.
file(MAKE_DIRECTORY "${MARKER_DIR}")
file(WRITE "${MARKER_DIR}/${KIND}" "mock console child invoked")
message(FATAL_ERROR "Denied gate unexpectedly invoked its mock console child")
