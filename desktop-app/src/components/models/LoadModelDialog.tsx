import { useState } from 'react';
import { useMutation, useQueryClient } from '@tanstack/react-query';
import toast from 'react-hot-toast';
import { FolderOpen } from 'lucide-react';
import {
  detectModelType, handleApiError, isProjectorFile, isTauriAvailable, loadModel, selectModelFile, type ScannedModel,
} from '../../lib/api';
import { formatSize, isFirstPart, modelIdFromPath } from '../../lib/firstModel';
import { projectorFor } from '../../lib/speech';
import { Alert, Button, Input, Modal, Select } from '../ui';

type FormType = 'auto' | 'llm' | 'diffusion' | 'vision' | 'speech';

const TYPES = [
  { value: 'auto', label: 'Find out by itself' },
  { value: 'llm', label: 'Text (chat)' },
  { value: 'diffusion', label: 'Creates images' },
  { value: 'vision', label: 'Vision (understands images)' },
  { value: 'speech', label: 'Speech (listens or speaks)' },
];

const HARDWARE = [
  { value: 'auto', label: 'Best for this computer' },
  { value: 'gpu', label: 'Graphics card (GPU)' },
  { value: 'cpu', label: 'Processor (CPU) only' },
];

const COMPANIONS = [
  { key: 'vae_path', label: 'VAE file' },
  { key: 't5xxl_path', label: 'T5-XXL or UMT5 file' },
  { key: 'clip_l_path', label: 'CLIP-L file' },
  { key: 'clip_g_path', label: 'CLIP-G file' },
] as const;

const typeOf = (path: string): FormType => {
  const type = path ? detectModelType(path) : 'auto';
  // The server decides about types this form has no choice for
  return type === 'llm' || type === 'diffusion' || type === 'vision' || type === 'speech' ? type : 'auto';
};

interface Props {
  initialPath: string;
  files: ScannedModel[];
  onClose: () => void;
}

export default function LoadModelDialog({ initialPath, files, onClose }: Props) {
  const queryClient = useQueryClient();
  const [path, setPath] = useState(initialPath);
  const [name, setName] = useState(modelIdFromPath(initialPath));
  const [type, setType] = useState<FormType>(typeOf(initialPath));
  const secondFile = (model: string) => (['vision', 'speech'].includes(typeOf(model)) ? projectorFor(model, files)?.path ?? '' : '');
  const [strategy, setStrategy] = useState('auto');
  const [projector, setProjector] = useState(secondFile(initialPath));
  const [companions, setCompanions] = useState<Record<string, string>>({});

  // Extra files belong to one model
  const choose = (next: string) => {
    setPath(next);
    setName(modelIdFromPath(next));
    setType(typeOf(next));
    setProjector(secondFile(next));
    setCompanions({});
  };

  const load = useMutation({
    mutationFn: () => loadModel({
      model_id: name.trim(),
      file_path: path.trim(),
      strategy,
      // The second file says whether a model listens or speaks
      model_type: type === 'speech' ? 'auto' : type,
      ...((type === 'vision' || type === 'speech') && projector ? { mmproj_path: projector } : {}),
      ...(type === 'diffusion' ? Object.fromEntries(Object.entries(companions).filter(([, value]) => value)) : {}),
    }),
    onSuccess: () => {
      void queryClient.invalidateQueries({ queryKey: ['models'] });
      toast.success(`${name.trim()} is ready`);
      onClose();
    },
  });

  const choices = files.filter(({ filename }) => !isProjectorFile(filename) && isFirstPart(filename));
  const projectors = files.filter(({ filename }) => isProjectorFile(filename));

  return (
    <Modal isOpen onClose={onClose} title="Load a model" size="lg">
      <form className="space-y-4" onSubmit={(event) => { event.preventDefault(); load.mutate(); }}>
        {choices.length > 0 && (
          <Select
            label="File in the models folder"
            value={choices.some((file) => file.path === path) ? path : ''}
            onChange={(event) => choose(event.target.value)}
            options={[
              { value: '', label: 'Choose a file' },
              ...choices.map((file) => ({ value: file.path, label: `${file.filename} (${formatSize(file.size_bytes)})` })),
            ]}
          />
        )}
        <div className="flex items-end gap-2">
          <div className="flex-1">
            <Input
              label={choices.length > 0 ? 'Or its path on the server' : 'Path of the file on the server'}
              value={path} onChange={(event) => choose(event.target.value)} placeholder="/models/my-model.gguf"
            />
          </div>
          {isTauriAvailable() && (
            <Button type="button" variant="secondary" onClick={() => { void selectModelFile().then((file) => { if (file) choose(file); }); }}>
              <FolderOpen className="w-4 h-4" /> Browse
            </Button>
          )}
        </div>
        <Input label="Name (apps use it to choose this model)" value={name} onChange={(event) => setName(event.target.value)} />
        <div className="grid sm:grid-cols-2 gap-4">
          <Select label="Kind of model" options={TYPES} value={type} onChange={(event) => setType(event.target.value as FormType)} />
          <Select label="Run on" options={HARDWARE} value={strategy} onChange={(event) => setStrategy(event.target.value)} />
        </div>

        {(type === 'vision' || type === 'speech') && (
          <>
            <Input
              label="Second file (its name usually contains mmproj)" list="projector-files" value={projector}
              onChange={(event) => setProjector(event.target.value)} placeholder="/models/mmproj-my-model.gguf"
            />
            <datalist id="projector-files">
              {projectors.map((file) => <option key={file.path} value={file.path} />)}
            </datalist>
            <p className="text-sm text-surface-500">{type === 'vision' ? 'Without this file, a vision model cannot see images.' : 'A speech model only works with this file.'} It is offered next to the model for download.</p>
          </>
        )}
        {type === 'diffusion' && (
          <details>
            <summary className="cursor-pointer text-sm font-medium text-surface-700 dark:text-surface-300">
              Extra files (only for models in several files, such as SD3, FLUX and Wan)
            </summary>
            <div className="grid sm:grid-cols-2 gap-4 mt-3">
              {COMPANIONS.map(({ key, label }) => (
                <Input
                  key={key} label={label} value={companions[key] ?? ''}
                  onChange={(event) => setCompanions({ ...companions, [key]: event.target.value })}
                />
              ))}
            </div>
          </details>
        )}

        {load.error && <Alert variant="error">{handleApiError(load.error)}</Alert>}

        <div className="flex justify-end gap-2 pt-2">
          <Button type="button" variant="secondary" onClick={onClose}>Cancel</Button>
          <Button type="submit" disabled={!path.trim() || !name.trim() || (type === 'speech' && !projector.trim()) || load.isPending}>
            {load.isPending ? 'Loading, this can take a while...' : 'Load'}
          </Button>
        </div>
      </form>
    </Modal>
  );
}
