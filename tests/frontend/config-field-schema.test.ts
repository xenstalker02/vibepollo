import { getConfigFieldDefinition } from '@web/configs/configFieldSchema';

const baseContext = {
  t: (key: string) => key,
  platform: 'windows',
  metadata: {},
};

describe('configFieldSchema', () => {
  test('matches the microphone packet buffer parser range and default', () => {
    // config.cpp accepts 2-16 packets and defaults to 2; the render stage has a
    // fixed two-packet prebuffer, so advertising one packet cannot reduce it.
    const field = getConfigFieldDefinition('mic_buffer_packets', {
      ...baseContext,
      currentValue: 2,
    });
    expect(field.kind).toBe('number');
    expect(field.min).toBe(2);
    expect(field.max).toBe(16);
    expect(field.placeholder).toBe('2');
    expect(field.step).toBe(1);
    expect(field.precision).toBe(0);
  });

  test.each([0, 1, '0', '1'])(
    'keeps back_button_timeout as a number field for %p',
    (currentValue) => {
      const field = getConfigFieldDefinition('back_button_timeout', {
        ...baseContext,
        currentValue,
        defaultValue: -1,
      });

      expect(field.kind).toBe('number');
    },
  );

  test.each([0, 1])(
    'infers checkbox fields from boolean-like numeric values when not overridden: %p',
    (currentValue) => {
      const field = getConfigFieldDefinition('custom_toggle', {
        ...baseContext,
        currentValue,
      });

      expect(field.kind).toBe('checkbox');
    },
  );

  test('omits optional metadata when a plain input has none', () => {
    const field = getConfigFieldDefinition('custom_text', {
      ...baseContext,
      currentValue: 'value',
    });

    expect('placeholder' in field).toBe(false);
    expect('durationUnit' in field).toBe(false);
  });
});
