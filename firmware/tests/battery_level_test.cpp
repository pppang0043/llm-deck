#include "battery_level.h"
#include <assert.h>

int main() {
  // 2026-10-24: 충전 중에 다시 켜면 93% 이던 것이 83% 로 떨어졌다 (충전 중 전압 4146 mV, 빼는 값 100 mV)
  {
    BatteryLevel fresh;
    int guess = fresh.update(4146, true, false, 0);
    assert(guess < 90);

    BatteryLevel level;
    level.resume(93);
    assert(level.update(4146, true, false, 0) == 93);
    // 이어 간 값에서 다시 내려가지 않는다
    assert(level.update(4146, true, false, 60000) == 93);
  }
  {
    // 끝나지 않은 충전은 99% 까지만
    BatteryLevel level;
    level.resume(100);
    assert(level.update(4146, true, false, 0) == 99);
  }
  {
    // 배터리로 켜졌으면 저장값을 쓰지 않는다 (꺼진 사이 줄었을 수 있다)
    BatteryLevel level;
    level.resume(93);
    assert(level.update(3820, false, false, 0) == 88);
  }
  {
    // 2026-11 실측: 화면을 끄고 3.70V 에서도 다 쓸 때까지 남은 시간의 70% 가 남아 있었다 (예전 표는 10%)
    assert(battery_discharge_pct(3695) == 71);
    assert(battery_discharge_pct(4100) == 100 && battery_discharge_pct(3000) == 0);
    // 충전 중 표는 그대로 (충전 시간과 맞는다)
    assert(battery_mv_to_pct(3820) == 50);
  }
  {
    // 전압으로 짐작한 값이 더 높으면 그것을 쓴다
    BatteryLevel level;
    level.resume(10);
    assert(level.update(4146, true, false, 0) > 10);
  }
  {
    // 처음 한 번만 쓴다: 뽑았다 다시 꽂으면 그때 전압으로
    BatteryLevel level;
    level.resume(93);
    level.update(4146, true, false, 0);
    level.update(0, false, false, 1000);  // 배터리 없음 → 처음부터
    assert(level.update(4146, true, false, 2000) < 90);
  }
  {
    // 켤 때 이미 꽂혀 있어 전압이 오른 뒤에야 전원을 확인했으면 (battery.cpp update) 오름 폭을 다시 재지 않고 지난 값(100 mV)을 쓴다.
    // 다시 재면 거의 0 이 되어 잔량을 높게 짐작했다
    BatteryLevel measured, kept;
    kept.skip_offset_measure();
    BatteryLevel *levels[] = {&measured, &kept};
    for (BatteryLevel *level : levels) {
      level->update(3900, false, false, 0);
      level->update(3905, true, false, 1000);
      level->update(3910, true, false, 125000);
    }
    assert(measured.charge_offset_mv() == 10);
    assert(kept.charge_offset_mv() == 100);
  }
  {
    // 저전압 차단: 배터리만으로 3.30V 아래가 3번 연달아일 때만. 외부 전원·켠 직후 30초·배터리 없음은 하지 않는다
    LowCutoff cut;
    assert(!cut.sample(3250, false, 40000) && !cut.sample(3250, false, 43000));
    assert(cut.sample(3250, false, 46000));
    LowCutoff blip;  // 한 번 튄 값은 처음부터 다시 센다
    assert(!blip.sample(3250, false, 40000) && !blip.sample(3250, false, 43000) && !blip.sample(3310, false, 46000));
    assert(!blip.sample(3250, false, 49000) && !blip.sample(3250, false, 52000) && blip.sample(3250, false, 55000));
    LowCutoff powered, early, none;
    for (uint32_t t = 40000; t < 60000; t += 3000) {
      assert(!powered.sample(3000, true, t));
      assert(!none.sample(100, false, t));
    }
    for (uint32_t t = 0; t < CUTOFF_AFTER_BOOT_MS; t += 3000) assert(!early.sample(3000, false, t));
    // 켤 때: 3.30V 아래면 다시 잔다. 타이머로 깼으면 3.45V 까지 기다린다 (쉬며 조금 돌아온 값으로 켜지 않게)
    assert(battery_boot_too_low(3299, false) && !battery_boot_too_low(3300, false));
    assert(battery_boot_too_low(3400, true) && !battery_boot_too_low(3450, true));
    assert(!battery_boot_too_low(1000, false) && !battery_boot_too_low(1000, true));  // 배터리 없이 USB 전원
  }
  return 0;
}
