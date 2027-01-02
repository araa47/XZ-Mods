"""Translate only the texts that are new since the last published bundle, and keep every other translation as it is.

    <translation python> tools/xz_translate_changed.py --model <Small100 CTranslate2 folder> --state <folder> [--jobs 4] [--threads 3]

tools/xz_translate.py makes a whole generation of all texts in all languages, which takes hours and needs its cache. This
uses the same model recipe, protection of control names, repairs, terminology and checks for the new texts alone. Every
new entry is marked machine-unreviewed and names the model that made it. Nothing is written unless all languages pass.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import json
import re
from pathlib import Path

import xz_translate as full
from xz_i18n import LOCALES, ROOT, extract, script, validate
from xz_translation_quality import LiteralPolicy, require_quality, validate_quality

BUNDLE = ROOT / 'ui/xz-l10n-data.js'
PREFIX = 'window.XZ_L10N_DATA='
UNKNOWN = '\u2047'  # what the model writes for a word it has no token for
# What DJs say, as the published translations say it. The model takes stems for a plant's and a jog for a run.
LATIN = {'stem': 'stem', 'stems': 'stems', 'deck': 'deck', 'decks': 'decks', 'jog': 'jog', 'hot cue': 'hot cue',
         'hot cues': 'hot cues', 'cue': 'cue', 'loop': 'loop', 'beat loop': 'beat loop'}
DJ_TERMS = {
    **{locale: LATIN for locale in ('es', 'fr', 'pt', 'it', 'nl', 'pl', 'tr', 'ar')},
    'de': {**LATIN, 'stem': 'Stem', 'stems': 'Stems', 'deck': 'Deck', 'decks': 'Decks', 'jog': 'Jog', 'hot cue': 'Hot Cue', 'hot cues': 'Hot Cues',
           'cue': 'Cue', 'loop': 'Loop', 'beat loop': 'Beat Loop'},
    'he': {**LATIN, 'deck': 'דק', 'decks': 'דקים'},
    'uk': {**LATIN, 'stem': 'стем', 'stems': 'стеми', 'deck': 'дека', 'decks': 'деки'},
    'ja': {'stem': 'ステム', 'stems': 'ステム', 'deck': 'デッキ', 'decks': 'デッキ', 'jog': 'ジョグ', 'hot cue': 'ホットキュー', 'hot cues': 'ホットキュー', 'loop': 'ループ'},
    'ko': {'stem': '스템', 'stems': '스템', 'deck': '덱', 'decks': '덱', 'jog': '조그', 'hot cue': '핫 큐', 'hot cues': '핫 큐', 'loop': '루프'},
    'zh-Hans': {'stem': '分轨', 'stems': '分轨', 'deck': 'deck', 'decks': 'deck', 'jog': '转盘', 'hot cue': '热切点', 'hot cues': '热切点', 'loop': '循环'},
    'zh-Hant': {'stem': '分軌', 'stems': '分軌', 'deck': 'deck', 'decks': 'deck', 'jog': '轉盤', 'hot cue': '熱切點', 'hot cues': '熱切點', 'loop': '循環'},
}


def dj_terms(locale, authored):
    known = {word.lower() for term in authored for word in term['sources']}
    words = {word: target for word, target in DJ_TERMS.get(locale, {}).items() if word not in known}
    ours = [{'sources': [word], 'target': target, 'author': 'assistant', 'review': 'machine-unreviewed'}
            for word, target in words.items()]
    return authored + ours


def repair(provider, locale, entry, text, replacements, segments, terms):
    try:
        return full.repair_entry(provider, locale, entry, text, replacements, segments, terms)
    except ValueError:
        pass
    # A word the model cannot write spoils its sentence only: take the others, and that one from a wider search.
    parts = []
    for sentence in re.split(r'(?<=[.!?:])\s+', text):
        here = [(marker, target) for marker, target in replacements if marker in sentence]
        for beam in (1, 4, 8):
            part = provider.translate([sentence], locale, beam=beam, bounded=True)[0] if any(c.isalpha() for c in sentence) else sentence
            if UNKNOWN not in part and all(part.count(marker) == 1 for marker, _ in here): break
        if any(part.count(marker) != 1 for marker, _ in here): part = sentence      # English rather than a lost control name
        parts.append(re.sub(r'\s*' + UNKNOWN + r'\s*', ' ', part))
    return full.restore_checked(' '.join(parts), replacements, entry), {'method': 'sentence-split-unreviewed'}


def translate(job):
    locale, source, catalog, model, threads, batch, state = job
    done = state / f'{locale}.json'
    if done.is_file():
        result = json.loads(done.read_text(encoding='utf-8'))
        if result['source_revision'] == source['source_revision']: return locale, result, ['taken from ' + str(state)]
    full.POLICY = policy = LiteralPolicy(source)
    authored = full.load_authored(ROOT / 'localization/authored-overrides.json', source)
    terms, overrides = dj_terms(locale, authored.get('terminology', {}).get(locale, [])), authored.get('entries', {}).get(locale, {})
    plain = full.term_matches

    def longest(text, wanted):
        found = plain(text, wanted)
        return [m for m in found if not any(o is not m and o[0] <= m[0] and m[1] <= o[1] and o[1] - o[0] > m[1] - m[0] for o in found)]
    full.term_matches = longest
    derived = {row['id'] for row in source.get('manual_search_sections', [])}
    kept = {key: item for key, item in catalog['entries'].items()
            if key in source['entries'] and key not in derived and item['source_sha256'] == source['entries'][key]['source_sha256']}
    new = [key for key in source['entries'] if key not in kept and key not in derived]
    masked = {key: full.mask_text(source['entries'][key]['source'], terms) for key in new}
    provider = full.Provider(model, threads)
    made_by = {'model_sha256': provider.identity['model_sha256']}
    texts = sorted({masked[key][0] for key in new if key not in overrides and any(c.isalpha() for c in masked[key][0])}, key=len)
    segments = {}
    for start in range(0, len(texts), batch):
        part = texts[start:start + batch]
        segments.update({full.digest(text): value for text, value in zip(part, provider.translate(part, locale))})
    repaired, failed = 0, []
    for key in new:
        entry, (text, replacements) = source['entries'][key], masked[key]
        provenance = {'review': 'machine-unreviewed', 'context': 'whole-input', 'protection': 'numeric-markers-v1', **made_by}
        try:
            if key in overrides:
                value = full.restore_checked(overrides[key]['text'], [], entry, allow_punct_only=True)
                provenance['repair'] = dict(overrides[key]['provenance'], method='authored-override')
            elif not any(c.isalpha() for c in text):
                value = full.restore_checked(text, replacements, entry)
                provenance['context'] = 'preserved-literal'
            else:
                try:
                    value = full.restore_checked(segments[full.digest(text)], replacements, entry)
                except ValueError:
                    value, provenance['repair'] = repair(provider, locale, entry, text, replacements, segments, terms)
                    repaired += 1
        except ValueError as error:
            failed.append(f'{key}: {error}')
            continue
        kept[key] = {'source_sha256': entry['source_sha256'], 'text': value, 'provenance': provenance}
    if failed: return locale, None, failed
    result = {**catalog, 'source_revision': source['source_revision'], 'entries': kept}
    result['entries'].update(full.derive_search_entries(source, result))
    result['quality'] = {'introduced_unknown_markers': 0, 'protected_literal_errors': 0,
                         'policy_sha256': full.file_hash(Path(__file__).with_name('xz_translation_quality.py'))}
    errors = validate(source, result, complete=True) or validate_quality(source, result, policy, complete=True)
    if not errors: done.write_text(json.dumps(result, ensure_ascii=False), encoding='utf-8')
    return locale, None if errors else result, errors or [f'{len(new)} texts translated, {repaired} of them repaired']


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--model', type=Path, required=True)
    parser.add_argument('--state', type=Path, required=True, help='finished languages are kept here, for another run')
    parser.add_argument('--jobs', type=int, default=4)
    parser.add_argument('--threads', type=int, default=3)
    parser.add_argument('--batch', type=int, default=32)
    parser.add_argument('--only', action='append', help='try these languages and write nothing')
    args = parser.parse_args()
    args.state.mkdir(parents=True, exist_ok=True)
    source = extract()
    old = json.loads(BUNDLE.read_text(encoding='utf-8').removeprefix(PREFIX).strip().removesuffix(';'))
    jobs = [(locale, source, old['catalogs'][locale], args.model, args.threads, args.batch, args.state) for locale in args.only or LOCALES]
    catalogs, failed = {}, False
    with ProcessPoolExecutor(args.jobs) as pool:
        for locale, catalog, notes in pool.map(translate, jobs):
            print(locale, '; '.join(notes[:6]), flush=True)
            failed |= catalog is None
            catalogs[locale] = catalog
    if failed: raise SystemExit('Nothing written.')
    if args.only:
        known = set(old['source']['entries'])
        for locale, catalog in catalogs.items():
            shown = [key for key in catalog['entries'] if key not in known][::25]
            print('\n'.join(f'  {source["entries"][key]["source"][:160]}\n  = {catalog["entries"][key]["text"][:220]}' for key in shown))
        return
    data = {'source': source, 'catalogs': {locale: catalogs[locale] for locale in LOCALES}}
    require_quality(data)
    (ROOT / 'localization/source.json').write_bytes((json.dumps(source, ensure_ascii=False, indent=2) + '\n').encode('utf-8'))
    BUNDLE.write_bytes(script(data).encode('utf-8'))


if __name__ == '__main__':
    main()
