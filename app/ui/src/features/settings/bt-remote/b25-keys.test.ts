import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { describe, expect, it } from 'vitest';
import { B25_KEYS } from './b25-keys';

describe('B25_KEYS', () => {
  it('has the 38 keys of the remote on the picture, and each key once', () => {
    const ids = B25_KEYS.map((key) => key.id);
    expect(B25_KEYS.filter((key) => key.box)).toHaveLength(38);
    expect(new Set(ids).size).toBe(ids.length);
  });

  it("lists the onn remotes' profile key below the picture", () => {
    const profile = B25_KEYS.find((key) => key.id === 'profile');
    expect(profile?.box).toBeUndefined();
    expect(profile?.nameKey).toBe('b25.key_profile');
  });

  it('names each key as hub_btstack reports it', () => {
    // parse_button() turns the remote's reports into these names, which the map file keys.
    const source = readFileSync(
      resolve(process.cwd(), '../../payload/source/hub_btstack/bt_remote.c'),
      'utf8',
    );
    const parser = source.slice(
      source.indexOf('parse_button('),
      source.indexOf('trigger_http_post'),
    );
    const reported = new Set(
      [...parser.matchAll(/return "([a-z0-9_]+)";/g)].map((match) => match[1]),
    );
    expect([...reported].sort()).toEqual(B25_KEYS.map((key) => key.id).sort());
  });

  it('keeps every key inside the picture', () => {
    for (const { id, box } of B25_KEYS) {
      if (!box) continue;
      const [left, top, width, height] = box;
      expect(left + width, id).toBeLessThanOrEqual(100);
      expect(top + height, id).toBeLessThanOrEqual(100);
    }
  });
});
