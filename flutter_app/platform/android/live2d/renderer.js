'use strict';
(async () => {
  const app = new PIXI.Application({backgroundAlpha: 0, resolution: Math.min(devicePixelRatio, 2), autoStart: false});
  if (!app.renderer.gl) throw Error('设备不支持 WebGL');
  app.ticker.maxFPS = 30;
  document.body.appendChild(app.view);
  PIXI.live2d.config.sound = false;
  const model = await PIXI.live2d.Live2DModel.from('model/model.model3.json', {autoInteract: false, autoUpdate: false});
  const internal = model.internalModel;
  const core = internal.coreModel;
  const refs = internal.settings.json.FileReferences;
  const motions = Object.keys(refs.Motions || {});
  const expressions = (refs.Expressions || []).map(e => e.Name);
  const canvasWidth = model.width, canvasHeight = model.height;
  model.anchor.set(.5);
  app.stage.addChild(model);
  function fit() {
    app.renderer.resize(Math.max(1,innerWidth), Math.max(1,innerHeight));
    model.scale.set(Math.min(innerWidth / canvasWidth, innerHeight / canvasHeight));
    model.position.set(innerWidth / 2, innerHeight / 2);
  }
  fit();
  window.addEventListener('resize', fit);
  const params = new Map();
  internal.on('beforeModelUpdate', () => {
    for (const [key, [value, weight]] of params) core.setParameterValueById(key, value, weight);
  });
  const limit = (n, low = -1) => Math.max(low, Math.min(1, Number(n) || 0));
  const focus = (x,y) => internal.focusController.focus(limit(x), limit(y));
  app.view.addEventListener('pointerdown', e => focus(2*e.clientX/innerWidth-1, 1-2*e.clientY/innerHeight));
  app.view.addEventListener('click', () => {
    if (motions.includes('TapBody')) model.motion('TapBody', undefined, 3);
    else if (expressions.length) model.expression();
  });
  window.petCommand = async (method,p) => {
    switch (method) {
      case 'live2d.playMotion': {
        const group = p.group || motions.find(m => m !== 'Idle') || motions[0];
        if (!motions.includes(group)) throw Error('动作组不存在');
        if (!await model.motion(group, p.index >= 0 ? p.index : undefined, p.priority || 3)) throw Error('无法播放动作');
        break;
      }
      case 'live2d.expression':
        if (!expressions.length || !await model.expression(p.random || !p.name ? undefined : p.name)) throw Error('表情不可用');
        break;
      case 'live2d.lookAt': focus(p.x,p.y); break;
      case 'live2d.parameter':
        if (!p.name || !Number.isFinite(p.value) || (!params.has(p.name) && params.size >= 128)) throw Error('无效模型参数');
        params.set(p.name,[p.value,limit(p.weight ?? 1,0)]); break;
      case 'live2d.mouth':
        if (p.value < 0) params.delete('ParamMouthOpenY');
        else params.set('ParamMouthOpenY',[limit(p.value,0),1]);
        break;
      case 'live2d.reset':
        params.clear(); focus(0,0);
        internal.motionManager.stopAllMotions();
        internal.motionManager.expressionManager?.resetExpression();
        break;
      default: throw Error('不支持的 Live2D 操作');
    }
  };
  app.ticker.add(() => model.update(app.ticker.deltaMS));
  window.petVisible = visible => visible ? app.start() : app.stop();
  app.view.addEventListener('webglcontextlost', () => PetLive.failed('WebGL 上下文丢失'));
  model.update(16);
  app.render();
  app.start();
  PetLive.ready(JSON.stringify({motions,expressions,canvasWidth,canvasHeight}));
})().catch(e => PetLive.failed(String(e)));
