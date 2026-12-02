import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import React from 'react';
import { renderToString } from 'react-dom/server';
import App from '../App';
import { ARDUINO_SKETCH_CODE, generateStandaloneHtml } from '../data/arduinoSketch';
import { parseSerialLine } from './serialParser';

function runTests() {
  // 1. Verify .ino file and ARDUINO_SKETCH_CODE are 100% synced
  const inoPath = path.resolve(
    process.cwd(),
    'arduino/AutoBin4x_Telemetry/AutoBin4x_Telemetry.ino'
  );
  const inoContent = fs.readFileSync(inoPath, 'utf8');
  assert.equal(
    ARDUINO_SKETCH_CODE,
    inoContent,
    'ARDUINO_SKETCH_CODE must match AutoBin4x_Telemetry.ino identically'
  );

  // 2. Verify WET event parsing (Servo 1 Homed to 90° before Servo 3 on D11 moves to 150°)
  const wetEv = parseSerialLine(
    'EVENT:WET|DIST:6|AI:WET|VALID:VALID|METAL_ADC:18|METAL:0|S1:90|S2:90|S3:150'
  );
  assert.equal(wetEv.eventCategory, 'WET');
  assert.equal(wetEv.distanceCm, 6);
  assert.equal(wetEv.aiClassification, 'WET');
  assert.equal(wetEv.aiValidity, 'VALID');
  assert.equal(wetEv.metalAdc, 18);
  assert.equal(wetEv.metalLatched, false);
  assert.equal(wetEv.servo1Angle, 90);
  assert.equal(wetEv.servo2Angle, 90);
  assert.equal(wetEv.servo3Angle, 150);
  assert.equal(wetEv.isTestSource, undefined);

  // 3. Verify DRY event parsing (Servo 1 Homed to 90° before Servo 2 on D10 moves to 30°)
  const dryEv = parseSerialLine(
    'EVENT:DRY|DIST:7|AI:DRY|VALID:VALID|METAL_ADC:22|METAL:0|S1:90|S2:30|S3:90'
  );
  assert.equal(dryEv.eventCategory, 'DRY');
  assert.equal(dryEv.aiClassification, 'DRY');
  assert.equal(dryEv.servo1Angle, 90);
  assert.equal(dryEv.servo2Angle, 30);
  assert.equal(dryEv.servo3Angle, 90);
  assert.equal(dryEv.metalLatched, false);

  // 4. Verify METAL event parsing (Servo 1 Homed to 90° before Servo 2 on D10 moves to 150°)
  const metalEv = parseSerialLine(
    'EVENT:METAL|DIST:7|AI:DRY|VALID:VALID|METAL_ADC:850|METAL:1|S1:90|S2:150|S3:90'
  );
  assert.equal(metalEv.eventCategory, 'METAL');
  assert.equal(metalEv.aiClassification, 'DRY');
  assert.equal(metalEv.metalAdc, 850);
  assert.equal(metalEv.metalLatched, true);
  assert.equal(metalEv.servo1Angle, 90);
  assert.equal(metalEv.servo2Angle, 150);
  assert.equal(metalEv.servo3Angle, 90);

  // 5. Verify UNKNOWN and CONFLICT AI error events (must NOT classify as DRY)
  const unknownEv = parseSerialLine(
    'EVENT:ERROR|REASON:AI_UNKNOWN|DIST:6|AI:UNKNOWN|VALID:UNKNOWN|METAL_ADC:40|METAL:0|S1:90|S2:90'
  );
  assert.equal(unknownEv.isErrorEvent, true);
  assert.equal(unknownEv.eventCategory, undefined);
  assert.equal(unknownEv.errorReason, 'AI_UNKNOWN');
  assert.equal(unknownEv.aiClassification, 'UNKNOWN');
  assert.equal(unknownEv.aiValidity, 'UNKNOWN');
  assert.equal(unknownEv.servo1Angle, 90);
  assert.equal(unknownEv.servo2Angle, 90);

  const conflictEv = parseSerialLine(
    'EVENT:ERROR|REASON:AI_CONFLICT|DIST:8|AI:CONFLICT|VALID:CONFLICT|METAL_ADC:45|METAL:0|S1:90|S2:90'
  );
  assert.equal(conflictEv.isErrorEvent, true);
  assert.equal(conflictEv.errorReason, 'AI_CONFLICT');
  assert.equal(conflictEv.aiClassification, 'CONFLICT');
  assert.equal(conflictEv.aiValidity, 'CONFLICT');

  // 6. Verify AI live pin telemetry formats (both combined & example syntax)
  const aiLine1 = parseSerialLine('AI:DRY=1|AI:WET=0');
  assert.equal(aiLine1.aiDryActive, true);
  assert.equal(aiLine1.aiWetActive, false);
  assert.equal(aiLine1.aiClassification, 'DRY');
  assert.equal(aiLine1.aiValidity, 'VALID');

  const aiConflict = parseSerialLine('AI:DRY=1|WET=1|CLASS=CONFLICT|VALID=CONFLICT');
  assert.equal(aiConflict.aiDryActive, true);
  assert.equal(aiConflict.aiWetActive, true);
  assert.equal(aiConflict.aiClassification, 'CONFLICT');
  assert.equal(aiConflict.aiValidity, 'CONFLICT');

  // 7. Verify Metal ADC telemetry & latch reset on STAGE:IDLE / HOME
  const metalTelemetry = parseSerialLine('METAL:ADC=845|THR=60|CONTACT=1|LATCHED=1');
  assert.equal(metalTelemetry.metalAdc, 845);
  assert.equal(metalTelemetry.metalThreshold, 60);
  assert.equal(metalTelemetry.metalContact, true);
  assert.equal(metalTelemetry.metalLatched, true);

  const stageIdle = parseSerialLine('STAGE:IDLE');
  assert.equal(stageIdle.stage, 'IDLE');
  assert.equal(stageIdle.metalLatched, false);
  assert.equal(stageIdle.metalContact, false);

  // 8. Verify Calibration heartbeat & Threshold ACK
  const calLine = parseSerialLine('CAL:ADC=18|THR=60|CONTACT=0|LATCHED=0|AI_DRY=0|AI_WET=0');
  assert.equal(calLine.metalAdc, 18);
  assert.equal(calLine.metalThreshold, 60);
  assert.equal(calLine.aiDryActive, false);
  assert.equal(calLine.aiWetActive, false);

  const thrAck = parseSerialLine('ACK:THRESHOLD=85');
  assert.equal(thrAck.metalThreshold, 85);

  // 9. Verify TEST command SOURCE:TEST separation
  const testLine = parseSerialLine(
    'EVENT:METAL|DIST:6|AI:DRY|VALID:VALID|METAL_ADC:850|METAL:1|S1:90|S2:150|S3:90|SOURCE:TEST'
  );
  assert.equal(testLine.eventCategory, 'METAL');
  assert.equal(testLine.isTestSource, true);

  // 10. Verify runtime Servo Angle & Trigger Distance configuration parsing
  const distAck = parseSerialLine('ACK:DIST_RANGE=3,18');
  assert.deepEqual(distAck.configPatch, { minDistanceCm: 3, maxDistanceCm: 18 });

  const s1Ack = parseSerialLine('ACK:S1_ANGLES=25,90,155,60');
  assert.deepEqual(s1Ack.configPatch, {
    s1Wet: 25,
    s1Home: 90,
    s1DryPass: 155,
    s1Sanitary: 60,
  });

  const s2Ack = parseSerialLine('ACK:S2_ANGLES=35,95,145');
  assert.deepEqual(s2Ack.configPatch, { s2Dry: 35, s2Home: 95, s2Metal: 145 });

  const s3Ack = parseSerialLine('ACK:S3_ANGLES=85,155');
  assert.deepEqual(s3Ack.configPatch, { s3Home: 85, s3Wet: 155 });

  const cfgLine = parseSerialLine('CFG:DIST=4,12|S1=20,90,160,55|S2=30,90,150|S3=90,150');
  assert.deepEqual(cfgLine.configPatch, {
    minDistanceCm: 4,
    maxDistanceCm: 12,
    s1Wet: 20,
    s1Home: 90,
    s1DryPass: 160,
    s1Sanitary: 55,
    s2Dry: 30,
    s2Home: 90,
    s2Metal: 150,
    s3Home: 90,
    s3Wet: 150,
  });

  const bootInfo = parseSerialLine('INFO:BOOT|MODE=WITBLOX_AI_D4_D5_METAL_A1|THR=60');
  assert.equal(bootInfo.isBootInfo, true);
  assert.equal(bootInfo.metalThreshold, 60);
  assert.equal(bootInfo.stage, 'IDLE');

  // 11. Verify standalone HTML output & inline script syntax check
  const standalone = generateStandaloneHtml();
  assert.ok(standalone.includes('WitBlox AI Vision'), 'Standalone HTML includes WitBlox AI UI');
  assert.ok(standalone.includes('Two-Plate Metal Contact'), 'Standalone HTML includes Metal A1 UI');
  const scriptMatch = standalone.match(/<script>([\s\S]*?)<\/script>/);
  assert.ok(scriptMatch && scriptMatch[1], 'Standalone HTML contains script block');
  new Function(scriptMatch[1]); // Throws SyntaxError if standalone JS has any syntax error

  // 12. Verify React <App /> renders without throwing
  const ssrHtml = renderToString(React.createElement(App));
  assert.ok(ssrHtml.includes('Auto Bin 4x'));
  assert.ok(ssrHtml.includes('WitBlox AI Vision Inputs'));
  assert.ok(ssrHtml.includes('Two-Plate Metal Contact'));
  assert.ok(ssrHtml.includes('Servo Angles &amp; Ultrasonic Trigger Settings'));

  // 13. Verify updated defaults and 6-second ultrasonic trigger delay in firmware
  assert.ok(
    inoContent.includes('const unsigned long ULTRASONIC_TRIGGER_DELAY_MS  = 6000;'),
    'Firmware includes 6s delay after ultrasonic trigger'
  );
  assert.ok(
    inoContent.includes('const int SERVO_WET_AUX_PIN = 11;') &&
      inoContent.includes('const int S1_WET      = 30;') &&
      inoContent.includes('const int S1_DRY_PASS = 140;') &&
      inoContent.includes('const int S2_DRY      = 40;') &&
      inoContent.includes('const int S2_METAL    = 140;') &&
      inoContent.includes('const int S3_WET      = 150;'),
    'Firmware defaults match S1(30/90/140), S2(40/90/140), S3(90/150 on D11)'
  );
  assert.ok(ssrHtml.includes('value="30"') && ssrHtml.includes('value="140"') && ssrHtml.includes('value="40"'));

  console.log('All 13 Auto Bin 4x integration tests passed!');
}

runTests();
