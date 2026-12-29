import { describe, expect, it } from 'vitest';
import { endOfDay, expiresSoon, expiryOf, isExpiryValid, networksOf, timeLeft } from './keyAccess';

const now = 1_800_000_000;

describe('the end of a key', () => {
  it('comes from a choice or a date', () => {
    expect(expiryOf({ choice: 'keep', date: '' }, now)).toBeUndefined();
    expect(expiryOf({ choice: 'never', date: '' }, now)).toBeNull();
    expect(expiryOf({ choice: '30', date: '' }, now)).toBe(now + 30 * 86400);
    expect(expiryOf({ choice: 'date', date: '2030-05-06' }, now)).toBe(Math.floor(new Date(2030, 4, 6, 23, 59, 59).getTime() / 1000));
  });

  it('must be a real day in the future', () => {
    expect(endOfDay('2030-02-31')).toBeNull();
    expect(endOfDay('')).toBeNull();
    expect(isExpiryValid({ choice: 'date', date: '' }, now)).toBe(false);
    expect(isExpiryValid({ choice: 'date', date: '2020-01-01' }, now)).toBe(false);
    expect(isExpiryValid({ choice: 'date', date: '2030-01-01' }, now)).toBe(true);
    expect(isExpiryValid({ choice: 'never', date: '' }, now)).toBe(true);
  });

  it('is shown in days, hours and minutes', () => {
    expect(timeLeft(now + 5 * 86400 + 99, now)).toBe('5 days');
    expect(timeLeft(now + 86400, now)).toBe('24 hours');
    expect(timeLeft(now + 7199, now)).toBe('119 minutes');
    expect(timeLeft(now + 60, now)).toBe('1 minute');
    expect(timeLeft(now + 5, now)).toBe('less than a minute');
    expect(timeLeft(now - 5, now)).toBe('less than a minute');
    expect(expiresSoon(now + 7 * 86400, now)).toBe(true);
    expect(expiresSoon(now + 8 * 86400, now)).toBe(false);
  });
});

it('reads addresses from lines and commas', () => {
  expect(networksOf(' 10.0.0.0/8\n192.168.1.20, ::1;10.0.0.0/8\n')).toEqual(['10.0.0.0/8', '192.168.1.20', '::1']);
  expect(networksOf(' \n ')).toEqual([]);
});
