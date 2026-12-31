// Which graphics cards models use, and why it is slow if there is none

import type { ModelInfo, ServerMetrics } from '../lib/api';
import { megabytes, onGpuPercent } from '../lib/format';
import { Card } from './ui';

const TEXT = 'text-sm text-surface-700 dark:text-surface-300';
const LINK = 'text-brand-600 dark:text-brand-400 underline';

export default function GpuCard({ gpu, models }: { gpu: NonNullable<ServerMetrics['gpu']>; models: ModelInfo[] }) {
  const divided = models.filter((model) => {
    const percent = onGpuPercent(model);
    return model.in_memory !== false && percent !== undefined && percent > 0 && percent < 100;
  });
  const loaded = models.some((model) => !model.server && model.in_memory !== false);
  return (
    <Card className="p-6 space-y-4">
      <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Graphics card (GPU)</h2>
      {gpu.devices.map((device, index) => {
        const total = device.total_mb;
        const known = total !== null && device.free_mb !== null;
        const used = known ? total - device.free_mb! : 0;
        const memory = known ? `${megabytes(used)} of ${megabytes(total)} used`
          : total !== null ? `${megabytes(total)}, does not say how much is used`
            : loaded ? 'Does not say how much memory it has' : 'Shows its memory when a model is loaded';
        return (
          <div key={index}>
            <div className="flex flex-wrap justify-between gap-x-4 text-sm">
              <span className="font-medium text-surface-900 dark:text-surface-100">{device.name}</span>
              <span className={TEXT}>
                {memory}
              </span>
            </div>
            {known && (
              <div className="h-2 mt-1.5 rounded-full overflow-hidden bg-brand-100 dark:bg-brand-900/40">
                <div className="h-full rounded-full bg-brand-500" style={{ width: `${Math.min((used / total) * 100, 100)}%` }} />
              </div>
            )}
          </div>
        );
      })}
      {gpu.devices.length > 0 && (
        <p className="text-sm text-surface-500">
          SnapLLM uses {gpu.devices.length > 1 ? 'them' : 'it'} through {gpu.support ?? 'the driver'}.{' '}
          {gpu.support === 'Metal'
            ? 'This is the part of the memory that macOS recommends for graphics, and what SnapLLM uses of it.'
            : 'Memory that other programs use counts too.'}
        </p>
      )}
      {gpu.devices.length === 0 && (
        <p className={TEXT}>
          {gpu.support
            ? `No graphics card that works with ${gpu.support} was found, so models run on the processor, which is slower. If this computer has one, install its current driver and start SnapLLM again.`
            : 'This version of SnapLLM does not use graphics cards, so models run on the processor, which is slower.'}
          {!gpu.support && (
            <>
              {' '}If this computer has one,{' '}
              <a className={LINK} href="https://github.com/maheshvaikri-code/snapllm/blob/main/QUICKSTART.md#option-1-download-pre-built-release" target="_blank" rel="noreferrer">
                choose the download for it
              </a>.
            </>
          )}
        </p>
      )}
      {divided.length > 0 && (
        <p className={TEXT}>
          Only a part of {divided.map((model) => model.name).join(' and of ')} is on the graphics card, and the processor does the rest.
          If there was not enough memory: a smaller version of the model answers faster, or unload other models and load it again.
        </p>
      )}
    </Card>
  );
}
