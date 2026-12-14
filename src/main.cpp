#include <Arduino.h>
#include <Adafruit_NeoPixel.h>
#include <DHT.h>

// --- 핀 번호 정의 ---
#define PIN_BTN 2
#define PIN_BUZZER 3
#define PIN_DHT 4
#define PIN_PWMA 5
#define PIN_NEOPIXEL 6
#define PIN_TRIG 7
#define PIN_ECHO 8
#define PIN_SERVO 9
#define PIN_AIN1 10
#define PIN_AIN2 11
#define PIN_LIGHT A0
#define PIN_POT A1

#define NUM_PIXELS 16 // 16구 NeoPixel Ring
#define DHTTYPE DHT22
#define LIGHT_THRESHOLD 65 // 조도 센서 통과 기준값 (65 이상, 0.5초 유지)

enum AlarmState { STATE_STANDBY, STATE_ARMED, STATE_ALARM };

Adafruit_NeoPixel strip(NUM_PIXELS, PIN_NEOPIXEL, NEO_GRBW + NEO_KHZ800);
DHT dht(PIN_DHT, DHTTYPE);

AlarmState currentState = STATE_STANDBY;
int missionStep = 0;

unsigned long lastSensorMs = 0;
unsigned long lastDhtMs = 0;
unsigned long lastSerialMs = 0;
unsigned long lastPulseMs = 0;
unsigned long armedStartMs = 0;
unsigned long alarmDelayMs = 3000; // 버튼 클릭 시 3초 고정
unsigned long stepCooldownUntil = 0;
unsigned long lightHoldStartMs = 0; // 조도 0.5초 유지 타이머
unsigned long distHoldStartMs = 0;  // 초음파 2초 유지 타이머

// --- 4단계 네오픽셀 다이얼 게임 변수 ---
int targetPixel = 0;
int lastPlayerPixel = -1;
unsigned long gameHoldStartMs = 0;

float currentTemp = 22.0f;
float currentHumi = 50.0f;
float baselineHumi = 50.0f;
float currentDist = 999.0f;
int currentLight = 0;
int currentPot = 0;

bool pulseToggle = false;
int servoPos = 20;
unsigned long servoMoveUntil = 0;

void moveServoTo(int angle) {
  servoPos = constrain(angle, 0, 180);
  servoMoveUntil = millis() + 600;
}

void pulseServo(int angle) {
  angle = constrain(angle, 0, 180);
  int pulseWidth = map(angle, 0, 180, 544, 2400);
  noInterrupts();
  digitalWrite(PIN_SERVO, HIGH);
  delayMicroseconds(pulseWidth);
  digitalWrite(PIN_SERVO, LOW);
  interrupts();
}

void setMotor(int speed, bool forward) {
  if (speed <= 0) {
    digitalWrite(PIN_AIN1, LOW);
    digitalWrite(PIN_AIN2, LOW);
    analogWrite(PIN_PWMA, 0);
    return;
  }
  digitalWrite(PIN_AIN1, forward ? HIGH : LOW);
  digitalWrite(PIN_AIN2, forward ? LOW : HIGH);
  analogWrite(PIN_PWMA, constrain(speed, 0, 255));
}

void setBuzzer(bool on) {
  if (on) {
    tone(PIN_BUZZER, 2000);
  } else {
    noTone(PIN_BUZZER);
  }
}

void playDingDongDaeng() {
  setMotor(0, true);
  tone(PIN_BUZZER, 523);
  delay(150);
  tone(PIN_BUZZER, 659);
  delay(150);
  tone(PIN_BUZZER, 784);
  delay(280);
  noTone(PIN_BUZZER);
}

float readDistanceCm() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);

  unsigned long duration = pulseIn(PIN_ECHO, HIGH, 20000);
  if (duration == 0)
    return 999.0f;
  return (duration * 0.0343f) / 2.0f;
}

void setAllColor(uint8_t r, uint8_t g, uint8_t b) {
  strip.clear();
  for (int i = 0; i < NUM_PIXELS; i++) {
    strip.setPixelColor(i, strip.Color(r, g, b, 0));
  }
  strip.show();
}

// 16구 기준 누적 게이지: [0~4(5칸): 빨강] + [5~9(5칸): 파랑] + [10~15(6칸): 초록]
void updateMissionLed(int step) {
  setMotor(0, true);
  noTone(PIN_BUZZER);
  delay(10);

  int p1 = NUM_PIXELS / 3;       // 5
  int p2 = (NUM_PIXELS * 2) / 3; // 10

  strip.clear();
  for (int i = 0; i < NUM_PIXELS; i++) {
    if (step >= 1 && i < p1) {
      strip.setPixelColor(i, strip.Color(255, 0, 0, 0));
    } else if (step >= 2 && i >= p1 && i < p2) {
      strip.setPixelColor(i, strip.Color(0, 80, 255, 0));
    } else if (step >= 3 && i >= p2) {
      strip.setPixelColor(i, strip.Color(0, 255, 0, 0));
    }
  }
  strip.show();
}

// 4단계 미니게임 화면 렌더링 (빨강: 목표, 파랑: 내 위치, 초록: 일치)
void renderDialGame(int playerPixel) {
  strip.clear();
  if (playerPixel == targetPixel) {
    strip.setPixelColor(targetPixel, strip.Color(0, 255, 0, 0));
  } else {
    strip.setPixelColor(targetPixel, strip.Color(255, 0, 0, 0));
    strip.setPixelColor(playerPixel, strip.Color(0, 150, 255, 0));
  }
  strip.show();
}

void enterStandby() {
  currentState = STATE_STANDBY;
  missionStep = 0;
  stepCooldownUntil = 0;
  lightHoldStartMs = 0;
  distHoldStartMs = 0;
  lastPlayerPixel = -1;
  gameHoldStartMs = 0;
  setMotor(0, true);
  setBuzzer(false);
  strip.clear();
  strip.show();
  moveServoTo(20);
  Serial.println("[STATE] -> STANDBY (Press BTN or 'A' to start 3s countdown)");
}

void enterArmed() {
  currentState = STATE_ARMED;
  armedStartMs = millis();
  alarmDelayMs = 3000;
  lightHoldStartMs = 0;
  distHoldStartMs = 0;
  lastPlayerPixel = -1;
  gameHoldStartMs = 0;
  setMotor(0, true);
  setBuzzer(false);
  setAllColor(0, 20, 80);
  moveServoTo(20);
  Serial.println("[STATE] -> ARMED (Triggers in 3s, or send 'T')");
}

void enterAlarm() {
  currentState = STATE_ALARM;
  missionStep = 0;
  stepCooldownUntil = 0;
  lightHoldStartMs = 0;
  distHoldStartMs = 0;
  lastPlayerPixel = -1;
  gameHoldStartMs = 0;
  baselineHumi = currentHumi;
  moveServoTo(20);
  updateMissionLed(0);
  Serial.print("[STATE] -> ALARM! Step 1: Light >= ");
  Serial.print(LIGHT_THRESHOLD);
  Serial.println(" for 0.5s");
}

void setup() {
  Serial.begin(9600);

  pinMode(PIN_BTN, INPUT_PULLUP);
  pinMode(PIN_BUZZER, OUTPUT);
  setBuzzer(false);

  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_SERVO, OUTPUT);
  digitalWrite(PIN_SERVO, LOW);

  pinMode(PIN_PWMA, OUTPUT);
  pinMode(PIN_AIN1, OUTPUT);
  pinMode(PIN_AIN2, OUTPUT);
  setMotor(0, true);

  dht.begin();

  strip.begin();
  strip.setBrightness(40);
  strip.clear();
  strip.show();

  enterStandby();
}

void loop() {
  unsigned long now = millis();

  if (Serial.available() > 0) {
    char cmd = toupper(Serial.read());
    if (cmd == 'S')
      enterStandby();
    else if (cmd == 'A')
      enterArmed();
    else if (cmd == 'T')
      enterAlarm();
  }

  bool btnPressed = (digitalRead(PIN_BTN) == LOW);
  currentPot = analogRead(PIN_POT);
  currentLight = analogRead(PIN_LIGHT);

  if (now - lastSensorMs >= 100) {
    lastSensorMs = now;
    currentDist = readDistanceCm();
  }

  if (now - lastDhtMs >= 2020) {
    lastDhtMs = now;
    float h = dht.readHumidity();
    float t = dht.readTemperature();
    if (!isnan(h) && !isnan(t)) {
      currentHumi = h;
      currentTemp = t;
    }
  }

  if (currentState == STATE_STANDBY) {
    static bool prevBtn = false;
    if (btnPressed && !prevBtn) {
      delay(30);
      if (digitalRead(PIN_BTN) == LOW) {
        enterArmed();
      }
    }
    prevBtn = btnPressed;
  } else if (currentState == STATE_ARMED) {
    if (now - armedStartMs >= alarmDelayMs) {
      enterAlarm();
    }
  } else if (currentState == STATE_ALARM) {
    if (now < stepCooldownUntil) {
      setBuzzer(false);
      setMotor(0, true);
    } else {
      if (now - lastPulseMs >= 250) {
        lastPulseMs = now;
        pulseToggle = !pulseToggle;
        setBuzzer(pulseToggle);
        int motorPower = (missionStep == 2) ? 150 : 255;
        setMotor(pulseToggle ? motorPower : 0, true);
      }

      if (missionStep == 0) {
        if (currentLight >= LIGHT_THRESHOLD) {
          if (lightHoldStartMs == 0) {
            lightHoldStartMs = now;
          } else if (now - lightHoldStartMs >= 500) {
            missionStep = 1;
            lightHoldStartMs = 0;
            distHoldStartMs = 0;
            updateMissionLed(1);
            playDingDongDaeng();
            stepCooldownUntil = millis() + 2000;
            Serial.println("[STEP 1 CLEAR] 5/16 Red Filled! -> Next: Hold Hand < 15cm for 2s");
          }
        } else {
          lightHoldStartMs = 0;
        }
      } else if (missionStep == 1) {
        if (currentDist > 0.0f && currentDist < 15.0f) {
          if (distHoldStartMs == 0) {
            distHoldStartMs = now;
          } else if (now - distHoldStartMs >= 2000) {
            missionStep = 2;
            distHoldStartMs = 0;
            updateMissionLed(2);
            playDingDongDaeng();
            if (millis() - lastDhtMs >= 2020) {
              float h = dht.readHumidity();
              if (!isnan(h))
                currentHumi = h;
              lastDhtMs = millis();
            }
            baselineHumi = currentHumi;
            float requiredRise = (baselineHumi >= 85.0f) ? 0.8f : 2.0f;
            float targetHumi = min(baselineHumi + requiredRise, 95.0f);
            stepCooldownUntil = millis() + 2000;
            Serial.print(
                "[STEP 2 CLEAR] 10/16 Red+Blue Filled! -> Next: Blow on DHT22 (Target >= ");
            Serial.print(targetHumi, 1);
            Serial.println("%)");
          }
        } else {
          distHoldStartMs = 0;
        }
      } else if (missionStep == 2) {
        float requiredRise = (baselineHumi >= 85.0f) ? 0.8f : 2.0f;
        if (currentHumi >= baselineHumi + requiredRise || currentHumi >= 95.0f) {
          missionStep = 3;
          randomSeed(millis() + currentLight + currentPot);
          targetPixel = random(0, NUM_PIXELS);
          lastPlayerPixel = -1;
          gameHoldStartMs = 0;
          updateMissionLed(3);
          playDingDongDaeng();
          stepCooldownUntil = millis() + 2000;
          Serial.print("[STEP 3 CLEAR] Final Dial Game! Match POT to LED #");
          Serial.println(targetPixel);
        }
      } else if (missionStep == 3) {
        int playerPixel = constrain(map(currentPot, 0, 1023, 0, NUM_PIXELS - 1), 0, NUM_PIXELS - 1);
        if (playerPixel != lastPlayerPixel) {
          lastPlayerPixel = playerPixel;
          renderDialGame(playerPixel);
        }

        if (playerPixel == targetPixel) {
          if (gameHoldStartMs == 0) {
            gameHoldStartMs = now;
          } else if (now - gameHoldStartMs >= 800) {
            setBuzzer(false);
            setMotor(0, true);
            setAllColor(0, 255, 0);
            playDingDongDaeng();
            Serial.println("[GAME CLEAR & ALARM OFF] Good Morning!");

            for (int i = 0; i < 30; i++) {
              pulseServo(170);
              delay(20);
            }
            delay(1000);
            enterStandby();
          }
        } else {
          gameHoldStartMs = 0;
        }
      }
    }
  }

  static unsigned long lastServoMs = 0;
  if (now < servoMoveUntil && now - lastServoMs >= 20) {
    lastServoMs = now;
    pulseServo(servoPos);
  }

  if (now - lastSerialMs >= 500) {
    lastSerialMs = now;
    Serial.print("STATE:");
    Serial.print(currentState);
    Serial.print(" | STEP:");
    Serial.print(missionStep);
    Serial.print("/3 | SET:");
    Serial.print(alarmDelayMs / 1000);
    Serial.print("s | L:");
    Serial.print(currentLight);
    Serial.print(" | D:");
    Serial.print(currentDist, 1);
    Serial.print(" | H:");
    Serial.print(currentHumi, 1);
    Serial.print("% | BTN:");
    Serial.println(btnPressed ? 1 : 0);
  }
}
