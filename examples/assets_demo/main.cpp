// shim の素材の部品を使う最小の例（ビルドの確認用。実機に書かない）。ビルド: pio run -e assets_demo_stopwatch / assets_demo_cores3
#include <M5Unified.h>
#include "launcher_shim.h"
#include "launcher_assets.h"
#include "launcher_touch.h"

static const uint8_t kHello[] = {'h', 'e', 'l', 'l', 'o'};
static const launcher::assets::Builtin kBuiltin[] = {{"hello.txt", kHello, sizeof(kHello)}};

void setup() {
  launcher::begin("assetsdemo", "0.0.1");
  auto cfg = M5.config();
  M5.begin(cfg);
  if (M5.getBoard() != m5::board_t::board_M5StackCoreS3 && M5.getBoard() != m5::board_t::board_M5StackCoreS3SE)   // StopWatch: IMU の向きの補正（app-guide.md 2.1）
    M5.Imu.setAxisOrder(m5::IMU_Class::axis_y_pos, m5::IMU_Class::axis_x_neg, m5::IMU_Class::axis_z_pos);
  launcher::assets::begin("assetsdemo", kBuiltin, sizeof(kBuiltin) / sizeof(kBuiltin[0]));
  uint32_t n = 0;
  char buf[16] = {};
  if (launcher::assets::size("hello.txt", n) && n < sizeof(buf) && launcher::assets::read("hello.txt", 0, buf, n))
    M5.Display.println(buf);
}

void loop() {
  M5.update();
  auto t = M5.Touch.getDetail();
  int x = t.x, y = t.y;
  launcher::touchFix(x, y);   // タッチの補正（shim/launcher_touch.h）の呼び方の見本
  (void)x; (void)y;
}
