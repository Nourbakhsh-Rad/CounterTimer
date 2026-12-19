/* Settings pages of the surgical triple timer (field descriptors only). */
'use strict';

(function () {
  const fields = [];
  ['A', 'B', 'C'].forEach((letter) => {
    const key = 'timer' + letter;
    fields.push(
      { path: key + '.name', label: 'Timer ' + letter + ' - name', type: 'text', required: true, maxLen: 20 },
      { path: key + '.alertMin', label: 'Timer ' + letter + ' - alert every', type: 'number', min: 0, max: 720, unit: 'min',
        hint: '0 = no periodic alert.' },
      { path: key + '.beeps', label: 'Timer ' + letter + ' - alert beeps', type: 'number', min: 1, max: 5 });
  });
  fields.push(
    { path: 'ui.sound', label: 'Sound', type: 'toggle', hint: 'Start-up default. Key 9 mutes until the next reboot.' },
    { path: 'ui.remote', label: 'Allow control from the web panel', type: 'toggle',
      hint: 'When off, timers can only be started, stopped and reset with the keypad.' },
    { path: 'ui.brightness', label: 'LED brightness', type: 'number', min: 10, max: 255 },
    { path: 'ui.alertLedSec', label: 'Alert LED time', type: 'number', min: 1, max: 60, unit: 's' },
    { path: 'ui.stopHoldMs', label: 'Hold to stop', type: 'number', min: 300, max: 3000, unit: 'ms' },
    { path: 'ui.resetHoldMs', label: 'Hold to reset', type: 'number', min: 800, max: 4000, unit: 'ms',
      hint: 'At least 300 ms longer than the stop hold time.' });

  Panel.formPage({ id: 'setup', title: 'Setup', icon: '\u2699', desc: 'Timer names, alerts, sound, LEDs and keypad.', fields }, 'security');
})();

Panel.formPage({ id: 'device', title: 'Device', icon: '\u25A3', desc: 'Changes here restart the device.',
  fields: [
    { path: 'device.name', label: 'Host name', type: 'text', required: true, maxLen: 31,
      validate: (v) => (/^[A-Za-z0-9-]+$/.test(v) ? '' : "Letters, digits and '-' only.") },
    { path: 'device.apMinutes', label: 'Access point stays on for', type: 'number', min: 0, max: 60, unit: 'min',
      hint: '0 = always on. After a restart or a press of the BOOT button.' },
    { path: 'device.apPassword', label: 'Access point password', type: 'password', placeholder: 'Unchanged',
      validate: (v) => (v && (v.length < 8 || v.length > 63) ? '8 to 63 characters.' : '') },
  ] }, 'security');
