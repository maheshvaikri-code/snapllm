// Passages of documents, each opens to show its text

import type { FoundPassage } from '../lib/api';

export default function PassageList({ passages }: { passages: FoundPassage[] }) {
  return (
    <ul className="space-y-2">
      {passages.map(({ number, document, page, text }) => (
        <li key={number}>
          <details className="group/passage rounded-lg border border-surface-200 dark:border-surface-700 text-left">
            <summary className="cursor-pointer px-3 py-2 text-sm text-surface-700 dark:text-surface-300">
              [{number}] <span className="font-medium break-words">{document}</span>{page !== null && `, page ${page}`}
              <span className="block truncate text-surface-500 group-open/passage:hidden">{text.slice(0, 200)}</span>
            </summary>
            <p className="px-3 pb-3 text-sm whitespace-pre-wrap break-words text-surface-600 dark:text-surface-300">{text}</p>
          </details>
        </li>
      ))}
    </ul>
  );
}

/** What an answer is based on: first the passages that it names, like [1]. */
export function AnswerPassages({ answer, passages }: { answer: string; passages: FoundPassage[] }) {
  const named = passages.filter(({ number }) => answer.includes(`[${number}]`));
  const others = passages.filter((passage) => !named.includes(passage));
  return (
    <div className="mt-3 max-w-full space-y-2" data-testid="chat-sources">
      {named.length > 0 && <PassageList passages={named} />}
      {others.length > 0 && (
        <details>
          <summary className="cursor-pointer text-sm text-surface-600 dark:text-surface-300">
            {named.length > 0 ? `${others.length} more ${others.length === 1 ? 'passage' : 'passages'} that the model got` : `The answer names no passage. The model got these ${others.length}`}
          </summary>
          <div className="mt-2"><PassageList passages={others} /></div>
        </details>
      )}
    </div>
  );
}
