import type { ModelInfo, ModelMetrics } from '../lib/api';
import { milliseconds, modelPlace, modelType, speed } from '../lib/format';
import { Badge, Card } from './ui';

interface Props {
  models: ModelInfo[];
  /** Models on other servers have none */
  metrics?: ModelMetrics[];
  /** Also shows how long requests take */
  detailed?: boolean;
}

const NUMBER = 'py-2 px-3 text-right tabular-nums text-surface-700 dark:text-surface-300 whitespace-nowrap';

export default function ModelTable({ models, metrics = [], detailed }: Props) {
  return (
    <Card className="p-6">
      <h2 className="text-lg font-semibold text-surface-900 dark:text-white mb-2">Models</h2>
      <div tabIndex={0} role="region" aria-label="Models" className="overflow-x-auto">
        <table className="w-full text-sm">
          <thead>
            <tr className="text-left text-surface-500 border-b border-surface-200 dark:border-surface-800">
              <th className="py-2 pr-3 font-medium">Model</th>
              <th className="py-2 px-3 font-medium">Type</th>
              <th className="py-2 px-3 font-medium">Runs on</th>
              <th className="py-2 px-3 font-medium text-right">Requests</th>
              {detailed && <th className="py-2 px-3 font-medium text-right">Tokens written</th>}
              {detailed && <th className="py-2 px-3 font-medium text-right">Running now</th>}
              {detailed && <th className="py-2 px-3 font-medium text-right">Average time</th>}
              <th className="py-2 pl-3 font-medium text-right">{detailed ? 'Average speed' : 'Last speed'}</th>
            </tr>
          </thead>
          <tbody>
            {models.map((model) => {
              const own = metrics.find((entry) => entry.model_name === model.id);
              const used = own !== undefined && own.requests > 0;
              return (
                <tr key={`${model.server ?? ''}/${model.id}`} className="border-b border-surface-100 dark:border-surface-800/60 last:border-0">
                  <td className="py-2 pr-3 max-w-[18rem]">
                    <span className="flex items-center gap-2">
                      <span className="truncate font-medium text-surface-900 dark:text-surface-100" title={model.name}>{model.name}</span>
                      {model.active && <Badge variant="success">Active</Badge>}
                    </span>
                  </td>
                  <td className="py-2 px-3 text-surface-700 dark:text-surface-300">{modelType(model.type)}</td>
                  <td className="py-2 px-3 text-surface-700 dark:text-surface-300 whitespace-nowrap">{modelPlace(model)}</td>
                  <td className={NUMBER}>{own ? own.requests.toLocaleString() : '–'}</td>
                  {detailed && <td className={NUMBER}>{own ? own.tokens_generated.toLocaleString() : '–'}</td>}
                  {detailed && <td className={NUMBER}>{own ? own.in_flight : '–'}</td>}
                  {detailed && <td className={NUMBER}>{used ? milliseconds(own.avg_latency_ms) : '–'}</td>}
                  <td className={`${NUMBER} pr-0`}>{speed(detailed ? own?.tokens_per_second : model.throughput_toks) ?? 'Not used yet'}</td>
                </tr>
              );
            })}
          </tbody>
        </table>
      </div>
    </Card>
  );
}
