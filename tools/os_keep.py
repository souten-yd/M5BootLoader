# PlatformIO の extra_scripts（M5OS の env だけ）: 公開する API の範囲（os/gen/keep_<機種>.rsp）があればリンクに渡す。
# 無いとき（tools/build_os.sh の 1 回目）は何もしない。
import os

Import("env")  # noqa: F821  (PlatformIO が与える)

board = env.subst("$PIOENV").replace("os_", "")  # noqa: F821
rsp = os.path.join(env.subst("$PROJECT_DIR"), "os", "gen", "keep_%s.rsp" % board)  # noqa: F821
if os.path.exists(rsp):
    env.Append(LINKFLAGS=["@" + rsp])  # noqa: F821
