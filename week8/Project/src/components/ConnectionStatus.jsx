// Week 7: shows whether the device (via the WebSocket server) is connected.
// Filled dot = connected, hollow dot = not connected.
function ConnectionStatus({ connected }) {
  return (
    <p className={'connection-status' + (connected ? ' is-connected' : '')} aria-live="polite">
      <span className="connection-dot" aria-hidden="true"></span>
      {connected ? 'Device connected' : 'Device not connected'}
    </p>
  );
}

export default ConnectionStatus;
