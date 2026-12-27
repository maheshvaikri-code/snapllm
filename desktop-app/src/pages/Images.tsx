// ============================================================================
// SnapLLM - Images
// Create images from a description
// ============================================================================

import { useEffect, useRef, useState } from 'react';
import { useMutation } from '@tanstack/react-query';
import { Bookmark, Download, ImagePlus, RotateCcw, Star, Trash2 } from 'lucide-react';
import { clsx } from 'clsx';
import NeedsModel from '../components/NeedsModel';
import { useModels } from '../hooks/useApi';
import { useSaved } from '../hooks/useSaved';
import { fetchProtectedAsset, generateImage, handleApiError } from '../lib/api';
import { duration } from '../lib/format';
import { resolveLoadedModelId } from '../lib/modelRouting';
import { Alert, Button, Card, EmptyState, IconButton, Input, Modal, Select, Slider, Spinner, Textarea } from '../components/ui';

interface GeneratedImage {
  id: string;
  /** What the page shows; belongs to this visit */
  url: string;
  sourceUrl: string;
  prompt: string;
  negativePrompt?: string;
  width: number;
  height: number;
  steps: number;
  cfgScale: number;
  seed: number;
  modelId: string;
  modelName?: string;
  createdAt: string;
  generationTime: number;
  starred: boolean;
}

interface SavedPrompt { id: string; text: string; negativePrompt?: string }

const SIZES = [
  { value: '512x512', label: 'Square, 512 × 512' },
  { value: '768x768', label: 'Square, 768 × 768' },
  { value: '1024x1024', label: 'Square, 1024 × 1024' },
  { value: '512x384', label: 'Wide, 512 × 384' },
  { value: '1024x576', label: 'Wide, 1024 × 576' },
  { value: '384x512', label: 'Tall, 384 × 512' },
  { value: '576x1024', label: 'Tall, 576 × 1024' },
];

const STYLES = [
  { name: 'Photo', prompt: 'photorealistic, highly detailed, professional photography' },
  { name: 'Drawing', prompt: 'pencil drawing, fine lines, detailed shading' },
  { name: 'Anime', prompt: 'anime style, clean lines, vivid colors' },
  { name: 'Oil painting', prompt: 'oil painting, visible brush strokes, rich colors' },
  { name: 'Watercolor', prompt: 'watercolor painting, soft colors, flowing' },
  { name: '3D', prompt: '3D render, soft light, high detail' },
];

/** The addresses of loaded pictures end with the visit */
const withoutUrls = (images: GeneratedImage[]) => images.map((image) => ({ ...image, url: image.sourceUrl }));

export default function Images() {
  const { data } = useModels();
  const models = (data?.models ?? []).filter((model) => model.type === 'diffusion' && model.status === 'loaded');
  const [chosenModel, setChosenModel] = useState('');
  const modelId = resolveLoadedModelId(chosenModel, models);

  const [prompt, setPrompt] = useState('');
  const [negative, setNegative] = useState('blurry, low quality, distorted');
  const [size, setSize] = useState('512x512');
  const [steps, setSteps] = useState(25);
  const [guidance, setGuidance] = useState(7.5);
  const [seed, setSeed] = useState('');

  const [images, setImages] = useSaved<GeneratedImage>('snapllm_generated_images', withoutUrls);
  const [prompts, setPrompts] = useSaved<SavedPrompt>('snapllm_saved_prompts');
  const [onlyFavorites, setOnlyFavorites] = useState(false);
  const [openId, setOpenId] = useState<string | null>(null);
  const [seconds, setSeconds] = useState(0);
  const urls = useRef(new Set<string>());

  // Pictures need the API key, so the browser cannot load them by itself
  const show = async (sourceUrl: string) => {
    const url = await fetchProtectedAsset(sourceUrl);
    urls.current.add(url);
    return url;
  };

  useEffect(() => {
    let left = false;
    const owned = urls.current;
    images.forEach((image) => {
      const sourceUrl = image.sourceUrl || image.url;
      fetchProtectedAsset(sourceUrl).then((url) => {
        if (left) { URL.revokeObjectURL(url); return; }
        owned.add(url);
        setImages((all) => all.map((entry) => (entry.id === image.id ? { ...entry, sourceUrl, url } : entry)));
      }).catch(() => undefined);
    });
    return () => {
      left = true;
      owned.forEach((url) => URL.revokeObjectURL(url));
      owned.clear();
    };
    // Only those from earlier visits
  }, []);

  const create = useMutation({
    mutationFn: async () => {
      const started = Date.now();
      const [width, height] = size.split('x').map(Number);
      const result = await generateImage({
        model: modelId, prompt, negative_prompt: negative, width, height, steps, cfg_scale: guidance,
        seed: seed.trim() ? Number(seed) : Math.floor(Math.random() * 2147483647),
      });
      const generationTime = Date.now() - started;
      return Promise.all(result.images.map(async (sourceUrl, index): Promise<GeneratedImage> => ({
        id: crypto.randomUUID(), url: await show(sourceUrl), sourceUrl, prompt, negativePrompt: negative,
        width, height, steps, cfgScale: guidance, seed: result.seed + index, modelId,
        modelName: models.find((model) => model.id === modelId)?.name, createdAt: new Date().toISOString(),
        generationTime, starred: false,
      })));
    },
    onSuccess: (added) => setImages((all) => [...added, ...all]),
  });

  useEffect(() => {
    if (!create.isPending) return;
    const started = Date.now();
    setSeconds(0);
    const timer = setInterval(() => setSeconds((Date.now() - started) / 1000), 1000);
    return () => clearInterval(timer);
  }, [create.isPending]);

  const useAgain = (image: GeneratedImage) => {
    setPrompt(image.prompt);
    setNegative(image.negativePrompt ?? '');
    setSize(`${image.width}x${image.height}`);
    setSteps(image.steps);
    setGuidance(image.cfgScale);
    setSeed(String(image.seed));
    setOpenId(null);
  };

  const download = (image: GeneratedImage) => {
    const link = document.createElement('a');
    link.href = image.url;
    link.download = `snapllm-${image.id}.png`;
    link.click();
  };

  const remove = (id: string) => {
    setOpenId(null);
    setImages((all) => all.filter((image) => image.id !== id));
  };

  const star = (id: string) =>
    setImages((all) => all.map((image) => (image.id === id ? { ...image, starred: !image.starred } : image)));

  const open = images.find((image) => image.id === openId);
  const shown = onlyFavorites ? images.filter((image) => image.starred) : images;
  const sizes = SIZES.some((entry) => entry.value === size) ? SIZES : [...SIZES, { value: size, label: size.replace('x', ' × ') }];

  return (
    <div className="space-y-6">
      <div>
        <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Images</h1>
        <p className="text-surface-500">Describe a picture and let an image model create it.</p>
      </div>

      {data && models.length === 0 && (
        <NeedsModel title="Load an image model first">
          Chat models cannot create pictures. You need a model such as Stable Diffusion, as a GGUF or safetensors file.
        </NeedsModel>
      )}

      <Card className="p-6">
        <form className="space-y-4" onSubmit={(event) => { event.preventDefault(); create.mutate(); }}>
          <Textarea
            label="What should the picture show?" rows={3} value={prompt} onChange={(event) => setPrompt(event.target.value)}
            placeholder="A lighthouse on a cliff at sunset, waves below"
          />
          <div className="flex flex-wrap items-center gap-2">
            <span className="text-sm text-surface-600 dark:text-surface-300">Add a style:</span>
            {STYLES.map((style) => (
              <Button
                key={style.name} type="button" variant="secondary" size="sm"
                onClick={() => setPrompt((text) => (text.trim() ? `${text.trim()}, ${style.prompt}` : style.prompt))}
              >
                {style.name}
              </Button>
            ))}
          </div>
          <div className="grid sm:grid-cols-2 gap-4">
            <Select label="Size" options={sizes} value={size} onChange={(event) => setSize(event.target.value)} />
            {models.length > 1 && (
              <Select
                label="Model" value={modelId} onChange={(event) => setChosenModel(event.target.value)}
                options={[{ value: '', label: 'Choose a model' }, ...models.map((model) => ({ value: model.id, label: model.name }))]}
              />
            )}
          </div>
          <details>
            <summary className="cursor-pointer text-sm font-medium text-surface-700 dark:text-surface-300">More settings</summary>
            <div className="grid sm:grid-cols-2 gap-x-6 gap-y-4 mt-4">
              <Input label="What it should not show" value={negative} onChange={(event) => setNegative(event.target.value)} />
              <Input
                label="Seed (the same number repeats a picture)" type="number" min={0} max={2147483647} value={seed}
                onChange={(event) => setSeed(event.target.value)} placeholder="Random"
              />
              <Slider label="Steps (more take longer)" min={1} max={60} value={steps} onChange={setSteps} />
              <Slider label="How closely it follows your text" min={0} max={20} step={0.5} value={guidance} onChange={setGuidance} />
            </div>
          </details>

          {create.error && <Alert variant="error">{handleApiError(create.error)}</Alert>}

          <div className="flex flex-wrap items-center gap-3">
            <Button type="submit" disabled={!prompt.trim() || !modelId || create.isPending}>
              <ImagePlus className="w-4 h-4" /> Create image
            </Button>
            <Button
              type="button" variant="secondary" disabled={!prompt.trim() || prompts.some((saved) => saved.text === prompt)}
              onClick={() => setPrompts((all) => [{ id: crypto.randomUUID(), text: prompt, negativePrompt: negative }, ...all])}
            >
              <Bookmark className="w-4 h-4" /> Save description
            </Button>
            {create.isPending && (
              <span role="status" className="flex items-center gap-2 text-sm text-surface-600 dark:text-surface-300">
                <Spinner size="sm" /> Creating the image for {duration(seconds)}
              </span>
            )}
          </div>
        </form>
      </Card>

      {prompts.length > 0 && (
        <details className="card p-4">
          <summary className="cursor-pointer font-medium text-surface-900 dark:text-white">Saved descriptions ({prompts.length})</summary>
          <ul className="mt-2 divide-y divide-surface-200 dark:divide-surface-800">
            {prompts.map((saved) => (
              <li key={saved.id} className="py-2 flex items-center gap-3">
                <span className="flex-1 min-w-0 text-sm break-words text-surface-700 dark:text-surface-300">{saved.text}</span>
                <Button
                  variant="secondary" size="sm"
                  onClick={() => { setPrompt(saved.text); if (saved.negativePrompt !== undefined) setNegative(saved.negativePrompt); }}
                >
                  Use
                </Button>
                <IconButton
                  icon={<Trash2 className="w-4 h-4" />} label="Delete this description"
                  onClick={() => setPrompts((all) => all.filter((entry) => entry.id !== saved.id))}
                />
              </li>
            ))}
          </ul>
        </details>
      )}

      <section className="space-y-3" aria-labelledby="gallery">
        <div className="flex flex-wrap items-center justify-between gap-3">
          <h2 id="gallery" className="text-lg font-semibold text-surface-900 dark:text-white">Your images</h2>
          {images.some((image) => image.starred) && (
            <Button variant="secondary" size="sm" aria-pressed={onlyFavorites} onClick={() => setOnlyFavorites(!onlyFavorites)}>
              <Star className={clsx('w-4 h-4', onlyFavorites && 'fill-current')} /> {onlyFavorites ? 'Show all' : 'Only favorites'}
            </Button>
          )}
        </div>
        {images.length === 0 ? (
          <Card><EmptyState title="No images yet" description="Pictures you create appear here. The list stays in this browser." /></Card>
        ) : (
          <ul className="grid grid-cols-2 md:grid-cols-3 xl:grid-cols-4 gap-4">
            {shown.map((image) => (
              <li key={image.id} className="relative">
                <button className="block w-full" onClick={() => setOpenId(image.id)}>
                  <img src={image.url} alt={image.prompt} className="w-full aspect-square object-cover rounded-xl bg-surface-200 dark:bg-surface-800" />
                </button>
                {image.starred && <Star className="absolute top-2 right-2 w-5 h-5 text-warning-500 fill-current" aria-label="Favorite" />}
              </li>
            ))}
          </ul>
        )}
      </section>

      {open && (
        <Modal isOpen onClose={() => setOpenId(null)} title="Image" size="xl">
          <div className="space-y-4">
            <img src={open.url} alt={open.prompt} className="max-h-[55vh] mx-auto rounded-xl" />
            <p className="text-surface-900 dark:text-white break-words">{open.prompt}</p>
            <p className="text-sm text-surface-500">
              {open.modelName ?? open.modelId} · {open.width} × {open.height} · {open.steps} steps · seed {open.seed} · made in {duration(open.generationTime / 1000)}
            </p>
            <div className="flex flex-wrap gap-2">
              <Button variant="secondary" onClick={() => download(open)}><Download className="w-4 h-4" /> Download</Button>
              <Button variant="secondary" onClick={() => useAgain(open)}><RotateCcw className="w-4 h-4" /> Use these settings</Button>
              <Button variant="secondary" aria-pressed={open.starred} onClick={() => star(open.id)}>
                <Star className={clsx('w-4 h-4', open.starred && 'fill-current')} /> {open.starred ? 'Remove from favorites' : 'Add to favorites'}
              </Button>
              <Button variant="secondary" onClick={() => remove(open.id)} title="The file stays on the server">
                <Trash2 className="w-4 h-4" /> Remove from this list
              </Button>
            </div>
          </div>
        </Modal>
      )}
    </div>
  );
}
