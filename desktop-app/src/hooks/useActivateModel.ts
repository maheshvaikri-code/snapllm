import { useCallback } from 'react';
import { useNavigate } from 'react-router-dom';
import { useQueryClient } from '@tanstack/react-query';
import { switchModel } from '../lib/api';
import { queryKeys } from './useApi';
import { useModelStore } from '../store';
import type { Model } from '../types';

/**
 * Make a loaded model the current one.
 *
 * Text models are switched on the server, so requests that omit a model use the
 * new one. Image and vision models have no server-side "current" slot; choosing
 * one opens the page that uses it. Resolves to the switch time, if there was one.
 */
export const useActivateModel = () => {
  const navigate = useNavigate();
  const queryClient = useQueryClient();
  const setActiveModel = useModelStore((state) => state.setActiveModel);

  return useCallback(async (model: Pick<Model, 'id' | 'type'>): Promise<number | null> => {
    if (model.type === 'diffusion' || model.type === 'vision') {
      navigate(model.type === 'diffusion' ? '/images' : '/vision');
      return null;
    }
    const response = await switchModel({ name: model.id });
    setActiveModel(model.id);
    void queryClient.invalidateQueries({ queryKey: queryKeys.models });
    return response.switch_time_ms;
  }, [navigate, queryClient, setActiveModel]);
};
