import { Card } from '../components/ui';

const ENGINES = [
  { name: 'llama.cpp', url: 'https://github.com/ggml-org/llama.cpp', text: 'runs text and vision models' },
  { name: 'stable-diffusion.cpp', url: 'https://github.com/leejet/stable-diffusion.cpp', text: 'creates images' },
];

const LINK = 'text-brand-600 dark:text-brand-400 underline';

export default function AboutPage() {
  return (
    <div className="max-w-3xl space-y-6">
      <div>
        <h1 className="text-2xl font-bold text-surface-900 dark:text-white">About SnapLLM</h1>
        <p className="text-surface-500">Version {__APP_VERSION__}, MIT License</p>
      </div>

      <Card className="p-6 space-y-4 text-surface-700 dark:text-surface-300">
        <p>
          SnapLLM is one server for AI models on this computer, on other servers and, if you allow it, in the cloud.
          Apps use it through one address and one API key.
        </p>
        <p>
          It sends no telemetry. Cloud providers are off until you allow them, and access from other computers
          needs an API key.
        </p>
        <div>
          <h2 className="font-semibold text-surface-900 dark:text-white mb-1">Built on open source</h2>
          <ul className="list-disc pl-5 space-y-1">
            {ENGINES.map((engine) => (
              <li key={engine.name}>
                <a href={engine.url} target="_blank" rel="noopener noreferrer" className={LINK}>{engine.name}</a> {engine.text} (MIT License)
              </li>
            ))}
          </ul>
        </div>
        <p>
          <a href="https://github.com/maheshvaikri-code/snapllm" target="_blank" rel="noopener noreferrer" className={LINK}>Source code and issues on GitHub</a>
        </p>
      </Card>

      <a href="https://aroora.ai" target="_blank" rel="noopener noreferrer" className="inline-flex items-center gap-3 text-sm text-surface-500">
        Developed by <img src="/logo_files/AROORA_315x91.png" alt="AroorA AI Lab" className="h-8" />
      </a>
    </div>
  );
}
