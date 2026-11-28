/* 每次只改变先后顺序或发送接纳数，便于对照其它条件相同的两次推演 */
(() => {
  function runExample(id, prefix, scenarios, update) {
    const lab = document.getElementById(id);
    if (!lab) return;
    const switcher = lab.querySelector("select");
    const next = lab.querySelector("#" + prefix + "-next");
    const back = lab.querySelector("#" + prefix + "-back");
    const readout = lab.querySelector("#" + prefix + "-readout");
    let step = 0;
    function render() {
      const frames = scenarios[switcher.value];
      const frame = frames[step];
      update(lab, frame);
      readout.textContent = "第 " + (step + 1) + " / " + frames.length + " 步　" + frame[0];
      back.disabled = step === 0;
      next.disabled = step === frames.length - 1;
    }
    switcher.addEventListener("change", () => { step = 0; render(); });
    back.addEventListener("click", () => { if (step > 0) step--; render(); });
    next.addEventListener("click", () => { if (step + 1 < scenarios[switcher.value].length) step++; render(); });
    lab.querySelector(".ex-controls").hidden = false;
    readout.hidden = false;
    render();
  }
  runExample("wait-lab", "wait", {
    reader: [
      ["data_ready=0。读进程进入 read，发现暂时没有结果。"],
      ["data_ready=0。读者在等待队列中睡眠，CPU 可以执行其他任务。"],
      ["data_ready=1。worker 发布结果并唤醒等待者，读者变为可运行。"],
      ["data_ready=0。读者获得 CPU 和锁，检查条件、复制结果并清除就绪位。"]
    ],
    worker: [
      ["data_ready=0。worker 已获安排，读者尚未进入 read。"],
      ["data_ready=1。worker 发布结果，唤醒时还没有等待的读者。"],
      ["data_ready=1。后来进入 read 的进程先检查条件，直接进入取结果的分支。"],
      ["data_ready=0。读者在锁内核对并复制结果，消费后清除就绪位。"]
    ]
  }, () => {});
  const initial = [
    ["初态。12 个可用对象都在池中。",12,0,0,0],
    ["预投。取 4 个空缓冲交给 RX，池剩 8 个。",8,4,0,0],
    ["两帧到达。2 个 RX 缓冲写好了数据，但尚未被 burst 交给应用。",8,4,0,0],
    ["取包。burst 交付 2 个 mbuf，应用现持有它们。",8,2,2,0],
    ["补位。模型为 RX 从池中投递 2 个新缓冲。",6,4,2,0]
  ];
  runExample("pool-lab", "pool", {
    short: initial.concat([
      ["短发。TX 只接收 1 个，另 1 个还归应用。",6,4,1,1],
      ["应用处理剩余项。按本例的短发策略，释放未接纳的 1 个。",7,4,0,1],
      ["发送侧回收。PMD 释放已完成的 1 个，4 个 RX 缓冲仍留在队列中。",8,4,0,0]
    ]),
    full: initial.concat([
      ["全收。TX 接收两个 mbuf，应用已交出它们。",6,4,0,2],
      ["核对返回值。未接纳数为 0，应用没有剩余项可释放。",6,4,0,2],
      ["发送侧回收。PMD 释放已完成的两个，4 个 RX 缓冲仍留在队列中。",8,4,0,0]
    ])
  }, (lab, frame) => {
    ["free","rx","app","tx"].forEach((name,index) => { lab.querySelector("#pool-" + name).value = String(frame[index + 1]); });
  });
})();
