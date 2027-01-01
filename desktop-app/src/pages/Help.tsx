// ============================================================================
// SnapLLM - Help
// ============================================================================

import { useState } from 'react';
import { Link } from 'react-router-dom';
import { Card, SearchInput } from '../components/ui';

interface Topic {
  title: string;
  lines: string[];
  /** Where to do it */
  link?: { path: string; label: string };
}

const TOPICS: Array<{ title: string; topics: Topic[] }> = [
  {
    title: 'First steps',
    topics: [
      {
        title: 'Get a first model',
        lines: [
          'While no model is loaded, the Dashboard suggests some that fit the computer that runs SnapLLM, with the speed to expect.',
          '"Get a model" on the Models page shows the same, and finds others on Hugging Face.',
          'Choose "Download", and then "Load and chat". SnapLLM gets the model from Hugging Face and checks the file.',
          'If downloads are turned off, the Dashboard shows a link and the folder for the file.',
        ],
        link: { path: '/', label: 'Open the Dashboard' },
      },
      {
        title: 'Load more models',
        lines: [
          'With "Get a model" on the Models page, you find and download other models.',
          'The page lists the files in the models folder. Several models can be loaded at once.',
          'Unloading a model frees its memory. The file stays.',
        ],
        link: { path: '/models', label: 'Open Models' },
      },
      {
        title: 'Connect an app',
        lines: [
          'Apps made for OpenAI use this server\'s address followed by /v1. Apps made for Anthropic use the address itself.',
          'Create a separate API key for each app, so that you can limit it or switch it off.',
        ],
        link: { path: '/docs/api', label: 'Open API Docs' },
      },
    ],
  },
  {
    title: 'Everyday use',
    topics: [
      {
        title: 'Ask about your documents',
        lines: [
          'Create a collection under Documents and add PDF, Word or text files. Then choose it in Chat under "Answer from".',
          'Answers name their passages, like [1]. Open a passage to check the answer: models can make mistakes.',
        ],
        link: { path: '/documents', label: 'Open Documents' },
      },
      {
        title: 'Create images',
        lines: ['Images need an image model such as Stable Diffusion. Chat models cannot create pictures.'],
        link: { path: '/images', label: 'Open Images' },
      },
      {
        title: 'Ask about pictures',
        lines: [
          'Add a picture to a chat with the button next to Send, or paste or drop it there. This needs a vision model.',
          'A vision model has two files: the model and its projector, whose name usually contains mmproj. Choose both when you load it.',
        ],
        link: { path: '/chat', label: 'Open Chat' },
      },
      {
        title: 'Let the model use tools',
        lines: [
          'An admin connects MCP servers under Tools, for example for files or calendars, and allows single tools.',
          'Then switch on "Use tools" in Chat. The model can suggest a call, and nothing runs before you allow it. Read what is sent first.',
        ],
        link: { path: '/chat', label: 'Open Chat' },
      },
      {
        title: 'Answer many questions at once',
        lines: [
          'Put one question on each line of a text file and choose it under Batch Processing, in "Large files in the background".',
          'You can close the page. When it is done, download a table with all answers. If it waits, it says why.',
        ],
        link: { path: '/batch', label: 'Open Batch Processing' },
      },
      {
        title: 'Write down speech, or read texts aloud',
        lines: [
          'Record something or choose a sound file under Speech, and a model such as Qwen3 ASR writes it down, also as subtitles.',
          'The other way round, Soprano or Qwen3 TTS read a text aloud. The page shows what to download.',
        ],
        link: { path: '/speech', label: 'Open Speech' },
      },
      {
        title: 'Ask about a long text',
        lines: ['Add the text under Contexts. The model reads it once; every question after that starts faster.'],
        link: { path: '/contexts', label: 'Open Contexts' },
      },
    ],
  },
  {
    title: 'For teams',
    topics: [
      {
        title: 'Give access and set limits',
        lines: [
          'An API key can have a role, limits per minute, day and month, a budget, and a list of models.',
          'It can also expire, or work only from some addresses. If somebody else may have it, renew it and stop the old key: the limits stay.',
        ],
        link: { path: '/keys', label: 'Open API Keys' },
      },
      {
        title: 'Let people make their own keys',
        lines: [
          'People who sign in with their company account can make keys for their editor or scripts. The keys share the limits of their owner.',
          'Allow it on the Single Sign-On page. People then see the page My API Keys.',
        ],
        link: { path: '/sign-on', label: 'Open Single Sign-On' },
      },
      {
        title: 'End access when somebody leaves',
        lines: ['Okta, Microsoft Entra and others can report deactivated accounts. Turn it on under When somebody leaves. Otherwise block the person there.'],
        link: { path: '/sign-on', label: 'Open Single Sign-On' },
      },
      {
        title: 'Share one budget',
        lines: ['API keys and people in a team share its limits. Pausing the team stops all of them at once.'],
        link: { path: '/teams', label: 'Open Teams' },
      },
      {
        title: 'Keep secrets away from the cloud',
        lines: ['Guardrails mask API keys, card numbers, email addresses or your own words in requests, or refuse those requests.'],
        link: { path: '/guardrails', label: 'Open Guardrails' },
      },
      {
        title: 'Pay once for the same question',
        lines: ['When a program sends exactly the same request again, SnapLLM can send the saved answer at once. Switch it on under Saved answers.'],
        link: { path: '/settings', label: 'Open Settings' },
      },
      {
        title: 'Hear about problems early',
        lines: ['SnapLLM can tell Slack, Discord, Microsoft Teams or your own program when a budget is nearly used or a server stops answering.'],
        link: { path: '/alerts', label: 'Open Alerts' },
      },
      {
        title: 'See where the time goes',
        lines: ['SnapLLM can send traces to Jaeger, Grafana and other tools: how long each request took, and which models were tried.'],
        link: { path: '/metrics', label: 'Open Metrics' },
      },
      {
        title: 'Keep the audit log safe',
        lines: ['SnapLLM can copy each new entry of the audit log to Splunk, Elasticsearch, Grafana Loki or another program.'],
        link: { path: '/audit', label: 'Open Audit Log' },
      },
      {
        title: 'Use other servers and the cloud',
        lines: [
          'Connect other SnapLLM, vLLM, SGLang or Ollama servers, or cloud providers.',
          'Cloud providers get no chats until an admin allows them in Server Settings.',
        ],
        link: { path: '/servers', label: 'Open Servers' },
      },
      {
        title: 'Keep working when a model fails',
        lines: ['A route is a name that stands for several models. If one cannot answer, the next one does.'],
        link: { path: '/routes', label: 'Open Routes' },
      },
    ],
  },
  {
    title: 'Words used here',
    topics: [
      { title: 'Token', lines: ['A piece of text, about four characters in English. Speed and limits are counted in tokens.'] },
      { title: 'vPID', lines: ['The SnapLLM name for keeping several loaded models, documents and chats ready, so that changing between them needs no reload.'] },
      { title: 'Context', lines: ['The text a model can see at one time: the chat so far, or a document you added.'] },
      { title: 'Q4, Q8, F16 in file names', lines: ['How precisely a model is stored. Q4 files are small and fast, Q8 is close to the original, F16 is large.'] },
    ],
  },
  {
    title: 'If something does not work',
    topics: [
      { title: 'Answers are slow', lines: ['Choose a smaller model or a Q4 file. A graphics card or an Apple computer with an M chip is much faster than a processor alone.'], link: { path: '/metrics', label: 'Open Metrics' } },
      { title: 'A model does not load', lines: ['It may be too large for the memory of this computer; it needs somewhat more memory than the size of its file. Unload other models or choose a smaller file.'], link: { path: '/models', label: 'Open Models' } },
      { title: 'The server asks for an API key', lines: ['Its first start created a key, and its log names the file. Enter the key in Server Settings, or ask an admin for one.'], link: { path: '/settings', label: 'Open Server Settings' } },
    ],
  },
];

export default function Help() {
  const [search, setSearch] = useState('');
  const query = search.trim().toLowerCase();
  const groups = TOPICS
    .map((group) => ({ ...group, topics: group.topics.filter((topic) => `${topic.title} ${topic.lines.join(' ')}`.toLowerCase().includes(query)) }))
    .filter((group) => group.topics.length > 0);

  return (
    <div className="space-y-6 max-w-5xl">
      <div>
        <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Help</h1>
        <p className="text-surface-500">Short answers, with a link to the right page.</p>
      </div>
      <SearchInput aria-label="Search help" placeholder="Search help" value={search} onChange={(event) => setSearch(event.target.value)} />

      {groups.map((group) => (
        <section key={group.title} className="space-y-3">
          <h2 className="text-lg font-semibold text-surface-900 dark:text-white">{group.title}</h2>
          <div className="grid md:grid-cols-2 gap-4">
            {group.topics.map((topic) => (
              <Card key={topic.title} className="p-4">
                <h3 className="font-medium text-surface-900 dark:text-white">{topic.title}</h3>
                {topic.lines.map((line) => <p key={line} className="mt-1 text-sm text-surface-600 dark:text-surface-300">{line}</p>)}
                {topic.link && (
                  <Link to={topic.link.path} className="inline-block mt-2 text-sm text-brand-600 dark:text-brand-400 underline">{topic.link.label}</Link>
                )}
              </Card>
            ))}
          </div>
        </section>
      ))}
      {groups.length === 0 && <p className="text-surface-500">Nothing found for “{search}”.</p>}

      <p className="text-sm text-surface-500">
        Something is missing or wrong? <a href="https://github.com/maheshvaikri-code/snapllm/issues" target="_blank" rel="noopener noreferrer" className="text-brand-600 dark:text-brand-400 underline">Tell us on GitHub</a>.
      </p>
    </div>
  );
}
