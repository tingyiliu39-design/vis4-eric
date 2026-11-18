import { useEffect, useRef, useState } from 'react';
import useWebSocketImport, { ReadyState } from 'react-use-websocket';
import { fakeDevice, initialMachine, isPreviewing, isSewing, statusOf, SLOWEST, FASTEST } from './machine';

import StatusBar from './components/StatusBar';
import PatternCard from './components/PatternCard';
import SpeedCard from './components/SpeedCard';
import StatusBadge from './components/StatusBadge';
import BatteryReadout from './components/BatteryReadout';
import StartButton from './components/StartButton';
import StitchCanvas from './components/StitchCanvas';
import ZoomArea from './components/ZoomArea';
import ConnectionStatus from './components/ConnectionStatus';

// Vite 8 imports this package as an object, not a function. This line works either way.
const useWebSocket = useWebSocketImport.default || useWebSocketImport;

// ------------------------------------------------------------
// Week 8: both directions, through the WebSocket server (week7/WSServer).
// The device (ESP32) is the real machine, so its state wins:
//   device -> screen  {"state": {"isOn": true, "mode": "running", "stitchPattern": "zigzag", ...}}
//   screen -> device  {"command": "setSpeed", "value": 0.4}   (same names as fakeDevice commands)
// Without the device, the screen runs on fakeDevice() as before.
// ------------------------------------------------------------
const DEVICE_FIELDS = ['isOn', 'mode', 'stitchPattern', 'speed', 'stitchSize', 'battery', 'warning'];
const EDITED_FIELD = { setPattern: 'stitchPattern', setSpeed: 'speed', setStitchSize: 'stitchSize' };
const LOCAL_EDIT_MS = 400;      // a value just changed on screen is not overwritten by an older device message
const DEVICE_TIMEOUT_MS = 3000; // the device says hello every second; silent for 3 s = gone

function App() {
  // all machine state lives in useState
  const [machine, setMachine] = useState(initialMachine);
  const [deviceSeenAt, setDeviceSeenAt] = useState(0);   // when the last device state arrived
  const [clock, setClock] = useState(0);                 // ticks once a second to notice a silent device
  const screen = useRef(null);         // the screen element, only used to measure it
  const localEdits = useRef({});       // field -> time it was last changed on screen
  const deviceLocked = useRef(null);   // the device's patternLocked count, last seen

  // a message from the device: take over its state
  function handleDeviceMessage(text) {
    let data;
    try {
      data = JSON.parse(text);
    } catch {
      return;                          // not JSON, ignore it
    }
    if (!data || typeof data.state !== 'object' || data.state === null) return;
    const state = data.state;
    const now = Date.now();
    setDeviceSeenAt(now);

    // the device refused a pattern change (dial turned while sewing): shake the slider too,
    // unless that refusal came from a change made here (it already shook)
    let refused = false;
    if (typeof state.patternLocked === 'number') {
      const changedHere = now - (localEdits.current.stitchPattern || 0) < LOCAL_EDIT_MS;
      refused = deviceLocked.current !== null && state.patternLocked > deviceLocked.current && !changedHere;
      deviceLocked.current = state.patternLocked;
    }
    const edits = { ...localEdits.current };

    setMachine((current) => {
      const next = { ...current };
      for (const key of DEVICE_FIELDS) {
        if (!(key in state)) continue;
        if (now - (edits[key] || 0) < LOCAL_EDIT_MS) continue;
        next[key] = state[key];
      }
      if (refused) next.patternLocked = current.patternLocked + 1;
      // new pattern or power change: the stitch row starts again (as in fakeDevice)
      if (next.stitchPattern !== current.stitchPattern || next.isOn !== current.isOn) next.stitchesSewn = 0;
      return next;
    });
  }

  const { sendMessage, readyState } = useWebSocket('ws://localhost:8080', {
    shouldReconnect: () => true,
    onMessage: (event) => {
      console.log('received:', event.data);   // log every incoming message
      handleDeviceMessage(event.data);
    },
  });
  const connected = readyState === ReadyState.OPEN;
  const deviceOnline = connected && deviceSeenAt > 0 && clock - deviceSeenAt < DEVICE_TIMEOUT_MS;

  // once a second: is the device still talking?
  useEffect(() => {
    const timer = setInterval(() => setClock(Date.now()), 1000);
    return () => clearInterval(timer);
  }, []);

  // as soon as we reach the server, ask the device for its state
  useEffect(() => {
    if (readyState === ReadyState.OPEN) sendMessage(JSON.stringify({ command: 'getState' }));
  }, [readyState, sendMessage]);

  // a control on screen: show it straight away (fakeDevice), and tell the device.
  // The device runs the same rules and answers with its state, which then wins.
  function send(command) {
    const field = EDITED_FIELD[command.type];
    if (field) localEdits.current[field] = Date.now();
    setMachine((current) => fakeDevice(current, command));
    if (deviceOnline) {
      const message = { command: command.type };
      if (command.value !== undefined) message.value = command.value;
      sendMessage(JSON.stringify(message));
    }
  }

  const sewing = isSewing(machine);
  const previewing = isPreviewing(machine);

  // every animation frame while sewing or previewing a speed:
  // with the device, only the stitch animation runs here (battery etc. come from the device);
  // without it, the fake device runs everything
  useEffect(() => {
    if (!sewing && !previewing) return;
    let last = null;
    let frame;
    function run(now) {
      if (last !== null) {
        const seconds = (now - last) / 1000;
        setMachine((current) => {
          if (!deviceOnline) return fakeDevice(current, { type: 'tick', seconds });
          const stitchesPerSecond = SLOWEST + (FASTEST - SLOWEST) * current.speed;
          return { ...current, stitchesSewn: current.stitchesSewn + stitchesPerSecond * seconds };
        });
      }
      last = now;
      frame = requestAnimationFrame(run);
    }
    frame = requestAnimationFrame(run);
    return () => cancelAnimationFrame(frame);
  }, [sewing, previewing, deviceOnline]);

  // finger position -> design pixels (the 402-wide screen may be scaled)
  function toDesignX(clientX) {
    const box = screen.current.getBoundingClientRect();
    return (clientX - box.left) / (box.width / 402);
  }

  const classes = ['screen'];
  if (machine.isOn) classes.push('is-on');
  if (sewing) classes.push('is-running');                     // the device shakes
  if (machine.isOn && machine.warning) classes.push('show-warning');
  if (machine.warning) classes.push('two-line-warning');

  return (
    <main
      ref={screen}
      className={classes.join(' ')}
      data-pattern={machine.stitchPattern}
      style={{
        '--speed': machine.speed,
        '--shake-time': (0.12 - 0.07 * machine.speed).toFixed(3) + 's',
      }}
    >
      <StatusBar />

      <h1 className="title">Handheld Sewing Machine</h1>

      <ConnectionStatus connected={deviceOnline} />

      <PatternCard
        pattern={machine.stitchPattern}
        lockedCount={machine.patternLocked}
        toDesignX={toDesignX}
        onSelect={(name) => send({ type: 'setPattern', value: name })}
      />

      <SpeedCard
        speed={machine.speed}
        toDesignX={toDesignX}
        onChange={(value) => send({ type: 'setSpeed', value })}
      />

      <section className="card card-main">
        <div className="pill">
          <StatusBadge status={statusOf(machine)} warning={machine.warning} />
          <BatteryReadout battery={machine.battery} />
          <StartButton
            isOn={machine.isOn}
            isRunning={machine.mode === 'running'}
            onLongPress={() => send({ type: 'power' })}
            onShortPress={() => send({ type: 'startPause' })}
          />
        </div>
      </section>

      <StitchCanvas
        pattern={machine.stitchPattern}
        size={machine.stitchSize}
        animating={sewing || previewing}
        stitchesSewn={machine.stitchesSewn}
      />

      <ZoomArea
        size={machine.stitchSize}
        onResize={(value) => send({ type: 'setStitchSize', value })}
      />
    </main>
  );
}

export default App;
