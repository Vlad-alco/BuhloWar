"""Read-only selection regression tests; optionally verify current real checkout."""
import unittest

from audit import current_handoff, index_item, source_section

SAMPLE = '''# План
<a id="new-chat"></a>

## Переход в новый чат · С56-28

Свежий шаг; всю аргументацию см. #a17-power.

**Предыдущая точка перехода С56-27**

Старая запись A11 не начата.
'''
DIALOGUE = '''<a id="a17"></a>
## А17 – первый вопрос
Сверь решение.
<a id="a17-power"></a>
### А17 – точное решение
**Автор:** А
Аргумент начинается здесь.
''' + 'Длинная аргументация. ' * 500 + '''
Последнее уточнение.
<a id="s56-28-mixer"></a>
### С56-28 А17 позднее уточнение
Новая запись.
<a id="a18"></a>
### A18
Не относится к A17.
'''

class SelectionTests(unittest.TestCase):
    def test_latest_only(self):
        actual = current_handoff(SAMPLE)
        self.assertIn("Свежий шаг", actual)
        self.assertNotIn("С56-27", actual)
        self.assertNotIn("A11", actual)

    def test_missing_and_oversized_handoff(self):
        with self.assertRaises(SystemExit):
            current_handoff('устаревшая запись')
        with self.assertRaises(SystemExit):
            current_handoff(SAMPLE.split('**Предыдущая')[0] + 'а'*13000)

    def test_exact_untruncated_section(self):
        line, section = source_section(DIALOGUE, 'a17-power')
        self.assertEqual(line, 4)
        self.assertIn('**Автор:** А', section)
        self.assertIn('Последнее уточнение.', section)
        self.assertGreater(len(section), 10000)
        self.assertNotIn('Новая запись.', section)

    def test_index_includes_later_related_anchor(self):
        found = [name for name, _, _ in index_item(DIALOGUE, 'A17')]
        self.assertEqual(found, ['a17','a17-power','s56-28-mixer'])

    def test_unknown_or_ambiguous_anchor(self):
        for doc, name in [(DIALOGUE, 'not-present'),(DIALOGUE + DIALOGUE,'a17-power')]:
            with self.assertRaises(SystemExit):
                source_section(doc,name)

if __name__ == '__main__':
    unittest.main()
